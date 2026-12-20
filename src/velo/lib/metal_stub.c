/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file metal_stub.c
 * @brief velo/metal.h off macOS: no Metal device, ever.
 *
 * The symbols exist on every platform so that `gpu/metal.velo` binds and
 * links everywhere (the host-export scan names every host `@extern`); a
 * program asks @ref velo_metal_device_count, sees 0 and skips. No device is
 * ever made, so every other call is reached only with NULL.
 */

#include <stddef.h>
#include <stdint.h>

#include "velo/metal.h"

int64_t
velo_metal_device_count(void)
{
    return 0;
}

velo_metal_device_t *
velo_metal_device_create(int64_t ordinal)
{
    (void)ordinal;
    return NULL;
}

void
velo_metal_device_destroy(velo_metal_device_t *dev)
{
    (void)dev;
}

const char *
velo_metal_device_name(const velo_metal_device_t *dev)
{
    (void)dev;
    return "";
}

int64_t
velo_metal_device_error_source(const velo_metal_device_t *dev)
{
    (void)dev;
    return VELO_METAL_SOURCE_VELO;
}

int64_t
velo_metal_device_error_code(const velo_metal_device_t *dev)
{
    (void)dev;
    return 0;
}

const char *
velo_metal_device_error(const velo_metal_device_t *dev)
{
    (void)dev;
    return "";
}

velo_metal_kernel_t *
velo_metal_kernel_create(velo_metal_device_t *dev, const char *source,
                         const char *name)
{
    (void)dev;
    (void)source;
    (void)name;
    return NULL;
}

void
velo_metal_kernel_destroy(velo_metal_kernel_t *kernel)
{
    (void)kernel;
}

int64_t
velo_metal_kernel_max_threads(const velo_metal_kernel_t *kernel)
{
    (void)kernel;
    return 0;
}

velo_metal_buffer_t *
velo_metal_buffer_create(velo_metal_device_t *dev, int64_t bytes)
{
    (void)dev;
    (void)bytes;
    return NULL;
}

void
velo_metal_buffer_destroy(velo_metal_buffer_t *buf)
{
    (void)buf;
}

int
velo_metal_buffer_write(velo_metal_buffer_t *buf, const void *src,
                        int64_t bytes)
{
    (void)buf;
    (void)src;
    (void)bytes;
    return 0;
}

int
velo_metal_buffer_read(const velo_metal_buffer_t *buf, void *dst, int64_t bytes)
{
    (void)buf;
    (void)dst;
    (void)bytes;
    return 0;
}

velo_metal_dispatch_t *
velo_metal_dispatch_create(velo_metal_kernel_t *kernel)
{
    (void)kernel;
    return NULL;
}

int
velo_metal_dispatch_set_buffer(velo_metal_dispatch_t *dispatch, int64_t index,
                               velo_metal_buffer_t *buf)
{
    (void)dispatch;
    (void)index;
    (void)buf;
    return 0;
}

int
velo_metal_dispatch_set_i32(velo_metal_dispatch_t *dispatch, int64_t index,
                            int32_t v)
{
    (void)dispatch;
    (void)index;
    (void)v;
    return 0;
}

int
velo_metal_dispatch_set_f32(velo_metal_dispatch_t *dispatch, int64_t index,
                            float v)
{
    (void)dispatch;
    (void)index;
    (void)v;
    return 0;
}

int
velo_metal_dispatch_run(velo_metal_dispatch_t *dispatch, int64_t groups,
                        int64_t threads)
{
    (void)dispatch;
    (void)groups;
    (void)threads;
    return 0;
}

void
velo_metal_dispatch_destroy(velo_metal_dispatch_t *dispatch)
{
    (void)dispatch;
}
