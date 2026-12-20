/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

#include "velo/lang/scratch_file.h"

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#include <stdint.h>
#include <windows.h>
#endif

/* @ref velo_lang_scratch_file (scratch_file.h). */
FILE *
velo_lang_scratch_file(void)
{
#if defined(_WIN32)
    wchar_t dir[MAX_PATH + 1];
    wchar_t path[MAX_PATH + 1];
    DWORD n = GetTempPathW(MAX_PATH + 1, dir);
    if (n == 0 || n > MAX_PATH || GetTempFileNameW(dir, L"vsh", 0, path) == 0) {
        return NULL;
    }
    HANDLE h =
        CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    NULL, CREATE_ALWAYS,
                    FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        (void)DeleteFileW(path);
        return NULL;
    }
    int fd = _open_osfhandle((intptr_t)h, _O_RDWR | _O_BINARY);
    if (fd < 0) {
        CloseHandle(h);
        return NULL;
    }
    FILE *file = _fdopen(fd, "w+b");
    if (file == NULL) {
        (void)_close(fd);
    }
    return file;
#else
    return tmpfile();
#endif
}
