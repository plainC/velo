/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file metal.m
 * @brief The Metal shim on macOS (see velo/metal.h).
 *
 * Built WITHOUT ARC: every object held across calls is owned by one explicit
 * reference (a `new...` / `Copy` result, or a `retain` of an autoreleased
 * one), released by the matching destroy. Every call into Metal runs inside an
 * autorelease pool of the entry point's own, since a C caller has none.
 */

#include "velo/metal.h"

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct velo_metal_device {
    id<MTLDevice> device;
    id<MTLCommandQueue> queue;
    char *name;
    int64_t err_source;
    int64_t err_code;
    char *err_msg;
};

struct velo_metal_kernel {
    velo_metal_device_t *dev;
    id<MTLComputePipelineState> pipeline;
};

struct velo_metal_buffer {
    velo_metal_device_t *dev;
    id<MTLBuffer> buffer;
    int64_t bytes;
};

struct velo_metal_dispatch {
    velo_metal_kernel_t *kernel;
    id<MTLCommandBuffer> commands;
    id<MTLComputeCommandEncoder> encoder;
    int ended;
};

static char *
dup_cstr(const char *s)
{
    size_t n = strlen(s);
    char *c = malloc(n + 1);
    if (c != NULL) {
        memcpy(c, s, n + 1);
    }
    return c;
}

/* Record a failure on @p dev: "<what>: <detail>". An allocation failure
 * keeps the code and leaves the message empty. */
static void
set_error(velo_metal_device_t *dev, int64_t source, int64_t code,
          const char *what, const char *detail)
{
    free(dev->err_msg);
    dev->err_source = source;
    dev->err_code = code;
    size_t n = strlen(what) + strlen(detail) + 3;
    dev->err_msg = malloc(n);
    if (dev->err_msg != NULL) {
        (void)snprintf(dev->err_msg, n, "%s: %s", what, detail);
    }
}

static void
set_nserror(velo_metal_device_t *dev, const char *what, NSError *err)
{
    if (err == nil) {
        set_error(dev, VELO_METAL_SOURCE_VELO, VELO_METAL_ERR_INVALID_VALUE,
                  what, "failed with no error object");
        return;
    }
    const char *text = [[err localizedDescription] UTF8String];
    set_error(dev, VELO_METAL_SOURCE_METAL, (int64_t)[err code], what,
              text != NULL ? text : "");
}

int64_t
velo_metal_device_count(void)
{
    @autoreleasepool {
        NSArray<id<MTLDevice>> *all = MTLCopyAllDevices();
        int64_t n = (int64_t)[all count];
        [all release];
        return n;
    }
}

velo_metal_device_t *
velo_metal_device_create(int64_t ordinal)
{
    @autoreleasepool {
        NSArray<id<MTLDevice>> *all = MTLCopyAllDevices();
        if (ordinal < 0 || (uint64_t)ordinal >= (uint64_t)[all count]) {
            [all release];
            return NULL;
        }
        velo_metal_device_t *dev = calloc(1, sizeof *dev);
        if (dev == NULL) {
            [all release];
            return NULL;
        }
        dev->device = [[all objectAtIndex:(NSUInteger)ordinal] retain];
        [all release];
        dev->queue = [dev->device newCommandQueue];
        const char *name = [[dev->device name] UTF8String];
        dev->name = dup_cstr(name != NULL ? name : "");
        if (dev->queue == nil || dev->name == NULL) {
            velo_metal_device_destroy(dev);
            return NULL;
        }
        return dev;
    }
}

void
velo_metal_device_destroy(velo_metal_device_t *dev)
{
    if (dev == NULL) {
        return;
    }
    @autoreleasepool {
        [dev->queue release];
        [dev->device release];
    }
    free(dev->name);
    free(dev->err_msg);
    free(dev);
}

const char *
velo_metal_device_name(const velo_metal_device_t *dev)
{
    return dev != NULL && dev->name != NULL ? dev->name : "";
}

int64_t
velo_metal_device_error_source(const velo_metal_device_t *dev)
{
    return dev != NULL ? dev->err_source : VELO_METAL_SOURCE_VELO;
}

int64_t
velo_metal_device_error_code(const velo_metal_device_t *dev)
{
    return dev != NULL ? dev->err_code : 0;
}

const char *
velo_metal_device_error(const velo_metal_device_t *dev)
{
    return dev != NULL && dev->err_msg != NULL ? dev->err_msg : "";
}

velo_metal_kernel_t *
velo_metal_kernel_create(velo_metal_device_t *dev, const char *source,
                         const char *name)
{
    if (dev == NULL || source == NULL || name == NULL) {
        return NULL;
    }
    @autoreleasepool {
        NSError *err = nil;
        NSString *src = [NSString stringWithUTF8String:source];
        NSString *fname = [NSString stringWithUTF8String:name];
        if (src == nil || fname == nil) {
            set_error(dev, VELO_METAL_SOURCE_VELO,
                      VELO_METAL_ERR_INVALID_VALUE, "compile",
                      "the source or the name is not UTF-8");
            return NULL;
        }
        id<MTLLibrary> lib = [dev->device newLibraryWithSource:src
                                                       options:nil
                                                         error:&err];
        if (lib == nil) {
            set_nserror(dev, "newLibraryWithSource", err);
            return NULL;
        }
        id<MTLFunction> fn = [lib newFunctionWithName:fname];
        [lib release];
        if (fn == nil) {
            set_error(dev, VELO_METAL_SOURCE_VELO, VELO_METAL_ERR_NOT_FOUND,
                      "newFunctionWithName",
                      "no kernel function of that name in the source");
            return NULL;
        }
        err = nil;
        id<MTLComputePipelineState> pipe =
            [dev->device newComputePipelineStateWithFunction:fn error:&err];
        [fn release];
        if (pipe == nil) {
            set_nserror(dev, "newComputePipelineStateWithFunction", err);
            return NULL;
        }
        velo_metal_kernel_t *k = calloc(1, sizeof *k);
        if (k == NULL) {
            [pipe release];
            set_error(dev, VELO_METAL_SOURCE_VELO,
                      VELO_METAL_ERR_OUT_OF_MEMORY, "compile",
                      "out of memory");
            return NULL;
        }
        k->dev = dev;
        k->pipeline = pipe;
        return k;
    }
}

void
velo_metal_kernel_destroy(velo_metal_kernel_t *kernel)
{
    if (kernel == NULL) {
        return;
    }
    @autoreleasepool {
        [kernel->pipeline release];
    }
    free(kernel);
}

int64_t
velo_metal_kernel_max_threads(const velo_metal_kernel_t *kernel)
{
    if (kernel == NULL) {
        return 0;
    }
    @autoreleasepool {
        return (int64_t)[kernel->pipeline maxTotalThreadsPerThreadgroup];
    }
}

velo_metal_buffer_t *
velo_metal_buffer_create(velo_metal_device_t *dev, int64_t bytes)
{
    if (dev == NULL) {
        return NULL;
    }
    if (bytes < 1) {
        set_error(dev, VELO_METAL_SOURCE_VELO, VELO_METAL_ERR_INVALID_VALUE,
                  "newBufferWithLength", "a buffer holds at least one byte");
        return NULL;
    }
    @autoreleasepool {
        velo_metal_buffer_t *b = calloc(1, sizeof *b);
        if (b != NULL) {
            b->buffer = [dev->device
                newBufferWithLength:(NSUInteger)bytes
                            options:MTLResourceStorageModeShared];
        }
        if (b == NULL || b->buffer == nil) {
            free(b);
            set_error(dev, VELO_METAL_SOURCE_VELO,
                      VELO_METAL_ERR_OUT_OF_MEMORY, "newBufferWithLength",
                      "out of device memory");
            return NULL;
        }
        b->dev = dev;
        b->bytes = bytes;
        return b;
    }
}

void
velo_metal_buffer_destroy(velo_metal_buffer_t *buf)
{
    if (buf == NULL) {
        return;
    }
    @autoreleasepool {
        [buf->buffer release];
    }
    free(buf);
}

/* The one size rule write and read share. */
static int
span_ok(const velo_metal_buffer_t *buf, int64_t bytes, const char *what)
{
    if (bytes < 0 || bytes > buf->bytes) {
        set_error(buf->dev, VELO_METAL_SOURCE_VELO,
                  VELO_METAL_ERR_INVALID_VALUE, what,
                  "the byte count is negative or over the buffer's size");
        return 0;
    }
    return 1;
}

int
velo_metal_buffer_write(velo_metal_buffer_t *buf, const void *src,
                        int64_t bytes)
{
    if (buf == NULL || src == NULL || !span_ok(buf, bytes, "write")) {
        return 0;
    }
    @autoreleasepool {
        memcpy([buf->buffer contents], src, (size_t)bytes);
    }
    return 1;
}

int
velo_metal_buffer_read(const velo_metal_buffer_t *buf, void *dst,
                       int64_t bytes)
{
    if (buf == NULL || dst == NULL || !span_ok(buf, bytes, "read")) {
        return 0;
    }
    @autoreleasepool {
        memcpy(dst, [buf->buffer contents], (size_t)bytes);
    }
    return 1;
}

velo_metal_dispatch_t *
velo_metal_dispatch_create(velo_metal_kernel_t *kernel)
{
    if (kernel == NULL) {
        return NULL;
    }
    velo_metal_device_t *dev = kernel->dev;
    @autoreleasepool {
        velo_metal_dispatch_t *d = calloc(1, sizeof *d);
        if (d == NULL) {
            set_error(dev, VELO_METAL_SOURCE_VELO,
                      VELO_METAL_ERR_OUT_OF_MEMORY, "launch",
                      "out of memory");
            return NULL;
        }
        d->kernel = kernel;
        d->commands = [[dev->queue commandBuffer] retain];
        if (d->commands == nil) {
            free(d);
            set_error(dev, VELO_METAL_SOURCE_VELO,
                      VELO_METAL_ERR_OUT_OF_MEMORY, "commandBuffer",
                      "the queue made no command buffer");
            return NULL;
        }
        d->encoder = [[d->commands computeCommandEncoder] retain];
        if (d->encoder == nil) {
            [d->commands release];
            free(d);
            set_error(dev, VELO_METAL_SOURCE_VELO,
                      VELO_METAL_ERR_OUT_OF_MEMORY, "computeCommandEncoder",
                      "the command buffer made no encoder");
            return NULL;
        }
        [d->encoder setComputePipelineState:kernel->pipeline];
        return d;
    }
}

/* The one rule every argument setter reads: a live dispatch, an index in
 * Metal's buffer table. */
static int
arg_ok(velo_metal_dispatch_t *d, int64_t index)
{
    if (d == NULL) {
        return 0;
    }
    if (d->ended || index < 0 || index > VELO_METAL_MAX_ARG_INDEX) {
        set_error(d->kernel->dev, VELO_METAL_SOURCE_VELO,
                  VELO_METAL_ERR_INVALID_VALUE, "launch",
                  "an argument index past Metal's buffer table, or a "
                  "dispatch that ran");
        return 0;
    }
    return 1;
}

int
velo_metal_dispatch_set_buffer(velo_metal_dispatch_t *dispatch, int64_t index,
                               velo_metal_buffer_t *buf)
{
    if (buf == NULL || !arg_ok(dispatch, index)) {
        return 0;
    }
    @autoreleasepool {
        [dispatch->encoder setBuffer:buf->buffer
                              offset:0
                             atIndex:(NSUInteger)index];
    }
    return 1;
}

int
velo_metal_dispatch_set_i32(velo_metal_dispatch_t *dispatch, int64_t index,
                            int32_t v)
{
    if (!arg_ok(dispatch, index)) {
        return 0;
    }
    @autoreleasepool {
        [dispatch->encoder setBytes:&v
                             length:sizeof v
                            atIndex:(NSUInteger)index];
    }
    return 1;
}

int
velo_metal_dispatch_set_f32(velo_metal_dispatch_t *dispatch, int64_t index,
                            float v)
{
    if (!arg_ok(dispatch, index)) {
        return 0;
    }
    @autoreleasepool {
        [dispatch->encoder setBytes:&v
                             length:sizeof v
                            atIndex:(NSUInteger)index];
    }
    return 1;
}

int
velo_metal_dispatch_run(velo_metal_dispatch_t *dispatch, int64_t groups,
                        int64_t threads)
{
    if (dispatch == NULL) {
        return 0;
    }
    velo_metal_device_t *dev = dispatch->kernel->dev;
    int64_t max = velo_metal_kernel_max_threads(dispatch->kernel);
    if (dispatch->ended || groups < 1 || groups > UINT32_MAX ||
        threads < 1 || threads > max) {
        set_error(dev, VELO_METAL_SOURCE_VELO, VELO_METAL_ERR_INVALID_VALUE,
                  "launch",
                  "a grid or block size out of range (a block holds at most "
                  "the kernel's max_threads), or a dispatch that ran");
        return 0;
    }
    @autoreleasepool {
        [dispatch->encoder
             dispatchThreadgroups:MTLSizeMake((NSUInteger)groups, 1, 1)
            threadsPerThreadgroup:MTLSizeMake((NSUInteger)threads, 1, 1)];
        [dispatch->encoder endEncoding];
        dispatch->ended = 1;
        [dispatch->commands commit];
        [dispatch->commands waitUntilCompleted];
        if ([dispatch->commands status] != MTLCommandBufferStatusCompleted) {
            set_nserror(dev, "commandBuffer", [dispatch->commands error]);
            return 0;
        }
        return 1;
    }
}

void
velo_metal_dispatch_destroy(velo_metal_dispatch_t *dispatch)
{
    if (dispatch == NULL) {
        return;
    }
    @autoreleasepool {
        /* Metal refuses to free an encoder that is still encoding. */
        if (!dispatch->ended) {
            [dispatch->encoder endEncoding];
        }
        [dispatch->encoder release];
        [dispatch->commands release];
    }
    free(dispatch);
}
