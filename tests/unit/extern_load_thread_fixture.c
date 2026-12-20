/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file extern_load_thread_fixture.c
 * @brief Test fixture: a loadable library that records the thread that
 *        loaded it, for test_lang_vm_complex_load's runtime="complex"
 *        load-placement pin. A library's initialiser runs on the thread
 *        that loads it (dlopen / LoadLibrary), so velo_fixture_loaded_here()
 *        answers whether the CALLING thread is the one that loaded the
 *        library. References no velo_* symbols, so it links and loads
 *        standalone.
 */

#include <stdint.h>

#if defined(_WIN32)
#include <windows.h>
#define FIXTURE_EXPORT __declspec(dllexport)

static DWORD g_loader;

BOOL WINAPI
DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)inst;
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        g_loader = GetCurrentThreadId();
    }
    return TRUE;
}

FIXTURE_EXPORT int32_t velo_fixture_loaded_here(void);

FIXTURE_EXPORT int32_t
velo_fixture_loaded_here(void)
{
    return GetCurrentThreadId() == g_loader ? 1 : 0;
}
#else
#include <pthread.h>

static pthread_t g_loader;

__attribute__((constructor)) static void
fixture_record_loader(void)
{
    g_loader = pthread_self();
}

int32_t velo_fixture_loaded_here(void);

int32_t
velo_fixture_loaded_here(void)
{
    return pthread_equal(pthread_self(), g_loader) ? 1 : 0;
}
#endif
