/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_bytesconv.c
 * @brief The VM's rows for the bytes <-> Array conversions: `to_le_bytes`,
 *        `from_le_bytes` and `fs.read_into`, each over the core the emitted
 *        C calls too (velo/lang/bytesconv.h, velo/lang/fslang.h). One call
 *        converts a whole Array or chunk: the VM pays one dispatch, never one
 *        per element.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h> /* snprintf */

#include "velo/lang/array.h"
#include "velo/lang/bytesconv.h"
#include "velo/lang/dtype.h"
#include "velo/lang/faultmsg.h" /* VELO_LANG_FAULT_OOM */
#include "velo/lang/fslang.h"
#include "velo/lang/native.h"
#include "velo/lang/native_internal.h"
#include "velo/lang/string.h"
#include "velo/lang/tensorkern.h" /* velo_tensor_ref_t */
#include "velo/lang/value.h"
#include "velo/types.h" /* velo_error_code_t */

/* The borrowed core view of the VM's Array @p a. */
static velo_tensor_ref_t
nat_array_ref(const struct velo_lang_array *a)
{
    velo_tensor_ref_t r;
    r.data = a->data;
    r.shape = a->shape;
    r.strides = a->strides;
    r.off = a->offset;
    r.dtype = a->dtype;
    r.ndim = a->ndim;
    return r;
}

/* `a.to_le_bytes()`: a[0] the Array, the result a bytes value. */
bool
nat_array_to_le_bytes(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)n;
    const struct velo_lang_array *arr = a[0].as.array;
    if (arr == NULL || arr->data == NULL) {
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        return false;
    }
    velo_tensor_ref_t r = nat_array_ref(arr);
    size_t len = velo_bytesconv_size(&r);
    char *bytes = NULL;
    struct velo_lang_string *s =
        velo_lang_string_alloc(ctx->strings, len, &bytes);
    if (s == NULL || !velo_bytesconv_encode((unsigned char *)bytes, &r,
                                            velo_bytesconv_swap_needed())) {
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

/* `Array[fmt].from_le_bytes(b)`: a[0] the format's dtype id (the compiler
 * pushes it from the call's recorded type), a[1] the bytes. */
bool
nat_array_from_le_bytes(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)n;
    velo_dtype_t d = (velo_dtype_t)a[0].as.i;
    const struct velo_lang_string *b = a[1].as.str;
    int64_t len = b != NULL ? (int64_t)velo_lang_str_len(b) : 0;
    int64_t count = velo_bytesconv_count(d, len);
    if (count < 0 || b == NULL) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        velo_bytesconv_count_fault(ctx->msg, sizeof(ctx->msg), d, len);
        return false;
    }
    struct velo_lang_array *arr =
        ctx->arrays != NULL ? velo_lang_array_new(ctx->arrays, d, &count, 1)
                            : NULL;
    if (arr == NULL || arr->data == NULL) {
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        return false;
    }
    velo_tensor_ref_t r = nat_array_ref(arr);
    (void)velo_bytesconv_decode(&r,
                                (const unsigned char *)velo_lang_str_bytes(b),
                                velo_bytesconv_swap_needed());
    *out = velo_lang_array_value(arr);
    return true;
}

/* `fs.read_into(f, pos, a)` -> `int ! IoError`: an IoError code is the
 * EXPECTED half (ctx->expected), a refusal a fault worded as fs.velo's
 * `_fault_on` words it. */
bool
nat_fs_read_into(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)n;
    const struct velo_lang_array *arr = a[2].as.array;
    if (arr == NULL) {
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        return false;
    }
    velo_tensor_ref_t r = nat_array_ref(arr);
    int64_t got = 0;
    int64_t rc = velo_fslang_read_into(a[0].as.file, a[1].as.i, &r, &got);
    if (rc < 0) {
        ctx->error = rc == VELO_FSLANG_OOM ? VELO_ERROR_OUT_OF_MEMORY
                                           : VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "fs.read_into(): %s",
                 velo_fslang_refusal_text(rc));
        return false;
    }
    if (rc > 0) {
        ctx->expected = true;
        ctx->error = (velo_error_code_t)rc;
        return false;
    }
    *out = velo_lang_int(got);
    return true;
}
