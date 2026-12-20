/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file file_map.c
 * @brief `fs.map_file`'s mapping of velo/file.h and the guarded copy through
 *        it (docs/file-api-design.md 7.6, *Designed so (M1)*).
 *
 * POSIX: a file truncated under a mapping raises SIGBUS where a page past
 * its new end is touched. One process-wide handler, installed by the first
 * map, turns a fault inside velo_file_map_copy's range on the faulting
 * thread into an IoError; every other SIGBUS goes to the action it
 * replaced. Windows needs no guard: a file with a mapped view cannot be
 * truncated.
 */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/file.h"

#if defined(_WIN32)
#include <io.h> /* _get_osfhandle */
#include <windows.h>
#else
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdatomic.h> /* atomic_signal_fence */
#include <sys/mman.h>
#include <sys/stat.h>
#endif

#include "velo/core/file_internal.h"
#include "velo/macros.h" /* VELO_THREAD_LOCAL */

#if !defined(_WIN32)

/* The copy a thread has in flight through a mapping. The handler reads it
 * only on the thread that faulted (SIGBUS is synchronous). */
typedef struct {
    sigjmp_buf jb;
    const char *lo;
    const char *hi;
    volatile sig_atomic_t armed;
} map_guard_t;

/* macOS keeps a thread marked as on its alternate stack until sigreturn,
 * and only a siglongjmp that restores the signal state clears the mark;
 * left set, the thread's next sigaltstack (ASan's at thread exit) fails
 * with EPERM. Linux reads the stack pointer instead, so it saves no mask
 * (no system call per copy). */
#if defined(__APPLE__)
#define MAP_JMP_SAVEMASK 1
#else
#define MAP_JMP_SAVEMASK 0
#endif

static VELO_THREAD_LOCAL map_guard_t tl_map_guard;
static struct sigaction g_map_prev_bus;
static pthread_once_t g_map_guard_once = PTHREAD_ONCE_INIT;
static bool g_map_guard_installed;
/* Copies armed in the process: while 0 a SIGBUS never touches the
 * thread-local (whose first use on a thread may allocate on macOS). */
static atomic_int g_map_armed_copies;

/* True for a SIGBUS sent by a program (kill, raise), not by a fault: its
 * si_addr is no address, and returning from it re-runs nothing. */
static bool
map_bus_is_sent(const siginfo_t *si)
{
    if (si == NULL || si->si_code == SI_USER || si->si_code == SI_QUEUE) {
        return true;
    }
#ifdef SI_TKILL
    if (si->si_code == SI_TKILL) {
        return true;
    }
#endif
#if defined(__APPLE__)
    /* macOS sends kill/raise with a fault's si_code (BUS_ADRALN) and no
     * address; a fault inside a mapping always names its (non-NULL)
     * address. */
    if (si->si_addr == NULL) {
        return true;
    }
#endif
    return false;
}

/* The default action: restored, then a sent signal is raised again (SIGBUS
 * is not blocked under SA_NODEFER) and a fault re-runs its instruction. */
static void
map_bus_default(int sig, bool sent)
{
    struct sigaction dfl;
    memset(&dfl, 0, sizeof dfl);
    dfl.sa_handler = SIG_DFL;
    sigemptyset(&dfl.sa_mask);
    (void)sigaction(sig, &dfl, NULL);
    if (sent) {
        (void)raise(sig);
    }
}

static void
map_bus_handler(int sig, siginfo_t *si, void *uc)
{
    bool sent = map_bus_is_sent(si);
    if (!sent && atomic_load(&g_map_armed_copies) > 0) {
        map_guard_t *g = &tl_map_guard;
        const char *at = (const char *)si->si_addr;
        if (g->armed && at >= g->lo && at < g->hi) {
            g->armed = 0;
            siglongjmp(g->jb, 1);
        }
    }
    /* Not ours: the action this handler replaced. Only the handler itself
     * is forwarded, with its SA_RESETHAND honoured; its mask is not. */
    struct sigaction prev = g_map_prev_bus;
    if ((prev.sa_flags & SA_RESETHAND) != 0) {
        struct sigaction dfl;
        memset(&dfl, 0, sizeof dfl);
        dfl.sa_handler = SIG_DFL;
        sigemptyset(&dfl.sa_mask);
        (void)sigaction(sig, &dfl, NULL);
    }
    if ((prev.sa_flags & SA_SIGINFO) != 0) {
        prev.sa_sigaction(sig, si, uc);
        return;
    }
    if (prev.sa_handler == SIG_IGN && sent) {
        return;
    }
    if (prev.sa_handler == SIG_DFL || prev.sa_handler == SIG_IGN) {
        /* An ignored hardware SIGBUS kills as the default does. */
        map_bus_default(sig, sent);
        return;
    }
    prev.sa_handler(sig);
}

static void
map_guard_install(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = map_bus_handler;
    /* NODEFER: a siglongjmp out of the handler leaves SIGBUS unblocked.
     * ONSTACK: harmless, and an embedder on an alternate stack needs it. */
    sa.sa_flags = SA_SIGINFO | SA_NODEFER | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    g_map_guard_installed = sigaction(SIGBUS, &sa, &g_map_prev_bus) == 0;
}

velo_error_code_t
velo_file_map(int fd, bool writable, void **base, size_t *len)
{
    *base = NULL;
    *len = 0;
    (void)pthread_once(&g_map_guard_once, map_guard_install);
    if (!g_map_guard_installed) {
        return VELO_ERROR_FILE_OPEN;
    }
    struct stat st;
    if (fstat(fd, &st) != 0) {
        return velo_file_open_error(errno);
    }
    if (!S_ISREG(st.st_mode)) {
        return VELO_ERROR_FILE_OPEN;
    }
    if (st.st_size <= 0) {
        return VELO_SUCCESS; /* nothing to map */
    }
    if ((uint64_t)st.st_size > (uint64_t)SIZE_MAX) {
        return VELO_ERROR_FILE_OPEN; /* past the address space */
    }
    int prot = PROT_READ | (writable ? PROT_WRITE : 0);
    void *p = mmap(NULL, (size_t)st.st_size, prot, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) {
        return velo_file_open_error(errno);
    }
    *base = p;
    *len = (size_t)st.st_size;
    return VELO_SUCCESS;
}

velo_error_code_t
velo_file_unmap(void *base, size_t len)
{
    if (base == NULL || len == 0) {
        return VELO_SUCCESS;
    }
    return munmap(base, len) == 0 ? VELO_SUCCESS : velo_file_open_error(errno);
}

velo_error_code_t
velo_file_map_flush(void *base, size_t len)
{
    if (base == NULL || len == 0) {
        return VELO_SUCCESS;
    }
    return msync(base, len, MS_ASYNC) == 0 ? VELO_SUCCESS
                                           : velo_file_open_error(errno);
}

velo_error_code_t
velo_file_map_copy(void *dst, const void *src, size_t n, const void *map_base,
                   size_t map_len)
{
    map_guard_t *g = &tl_map_guard;
    if (sigsetjmp(g->jb, MAP_JMP_SAVEMASK) != 0) {
        /* The file shrank under the mapping. A handler that runs ours from
         * its own (a sanitizer's) may have left SIGBUS blocked. */
        sigset_t bus;
        sigemptyset(&bus);
        sigaddset(&bus, SIGBUS);
        (void)pthread_sigmask(SIG_UNBLOCK, &bus, NULL);
        atomic_fetch_sub(&g_map_armed_copies, 1);
        return VELO_ERROR_FILE_OPEN;
    }
    g->lo = (const char *)map_base;
    g->hi = (const char *)map_base + map_len;
    atomic_fetch_add(&g_map_armed_copies, 1);
    g->armed = 1;
    /* The fences keep the copy between the stores the handler reads. */
    atomic_signal_fence(memory_order_seq_cst);
    memcpy(dst, src, n);
    atomic_signal_fence(memory_order_seq_cst);
    g->armed = 0;
    atomic_fetch_sub(&g_map_armed_copies, 1);
    return VELO_SUCCESS;
}

#else /* _WIN32 */

static velo_error_code_t
map_win_error(DWORD err)
{
    switch (err) {
    case ERROR_ACCESS_DENIED:
        return VELO_ERROR_FILE_PERMISSION;
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_OUTOFMEMORY:
        return VELO_ERROR_OUT_OF_MEMORY;
    default:
        return VELO_ERROR_FILE_OPEN;
    }
}

velo_error_code_t
velo_file_map(int fd, bool writable, void **base, size_t *len)
{
    *base = NULL;
    *len = 0;
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) {
        return VELO_ERROR_FILE_OPEN;
    }
    if (GetFileType(h) != FILE_TYPE_DISK) {
        return VELO_ERROR_FILE_OPEN;
    }
    LARGE_INTEGER size;
    if (!GetFileSizeEx(h, &size)) {
        return map_win_error(GetLastError());
    }
    if (size.QuadPart <= 0) {
        return VELO_SUCCESS; /* an empty file cannot be mapped here */
    }
    if ((uint64_t)size.QuadPart > (uint64_t)SIZE_MAX) {
        return VELO_ERROR_FILE_OPEN; /* past the address space */
    }
    HANDLE m = CreateFileMappingW(
        h, NULL, writable ? PAGE_READWRITE : PAGE_READONLY, 0, 0, NULL);
    if (m == NULL) {
        return map_win_error(GetLastError());
    }
    void *p =
        MapViewOfFile(m, writable ? FILE_MAP_WRITE : FILE_MAP_READ, 0, 0, 0);
    DWORD err = GetLastError();
    CloseHandle(m); /* the view keeps the mapping */
    if (p == NULL) {
        return map_win_error(err);
    }
    *base = p;
    *len = (size_t)size.QuadPart;
    return VELO_SUCCESS;
}

velo_error_code_t
velo_file_unmap(void *base, size_t len)
{
    if (base == NULL || len == 0) {
        return VELO_SUCCESS;
    }
    return UnmapViewOfFile(base) ? VELO_SUCCESS : map_win_error(GetLastError());
}

velo_error_code_t
velo_file_map_flush(void *base, size_t len)
{
    if (base == NULL || len == 0) {
        return VELO_SUCCESS;
    }
    return FlushViewOfFile(base, len) ? VELO_SUCCESS
                                      : map_win_error(GetLastError());
}

velo_error_code_t
velo_file_map_copy(void *dst, const void *src, size_t n, const void *map_base,
                   size_t map_len)
{
    (void)map_base;
    (void)map_len;
    memcpy(dst, src, n);
    return VELO_SUCCESS;
}

#endif
