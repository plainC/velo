/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file extern_ffi.c
 * @brief The bytecode VM's `@extern` C-FFI (see extern_ffi.h).
 *
 * The ONE translation unit that sees `<ffi.h>`. Everything else refers to a
 * descriptor's cache as an opaque `void *`, so libffi is contained here and the
 * whole feature is gated on VELO_LANG_HAVE_FFI: without it, a call returns
 * "unsupported" and the compiler refuses an extern program up front.
 */

#include "velo/lang/extern_ffi.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/chan_host.h"   /* the Emit host + envelope + stub (GI 7a) */
#include "velo/extern_pool.h" /* pool acquire/release + the S6a job count */
#include "velo/future.h"      /* the dispatched job's completion future */
#include "velo/lang/array.h" /* velo_lang_array: the Array[U8] buffer's storage */
#include "velo/lang/ast.h" /* velo_ast_node_t: the `Out[T]` annotation shape */
#include "velo/lang/dtype.h" /* velo_dtype_name: an `Array[T]` param's dtype */
#include "velo/lang/extern_abi.h" /* the scalar row table */
#include "velo/lang/faultmsg.h"   /* EXTERN_NO_SCHEDULER, _STRIDED_BUF */
#include "velo/lang/meta.h" /* velo_lang_extern_runtime_t (desc->runtime) */
#include "velo/macros.h"    /* VELO_CONTAINER_OF */
#include "velo/qsbr.h"
#include "velo/ref.h"       /* velo_ref_inc: the job's own future reference */
#include "velo/scheduler.h" /* velo_scheduler_queue_task */
#include "velo/task.h"      /* the job task's header + run_fn macros */
#include "velo/task_pipeline.h" /* g_velo_schedulers: the dispatch target */
#include "velo/utils/log.h"     /* the mislabeled-noreturn warning */

/* --- boundary-type classification (needed with or without libffi: the checker
 * recognises a boundary annotation regardless of whether the VM can call) ---
 */

/* --- the scalar row table's expansions: every answer below
 * about a SCALAR ctype is read off VELO_EXTERN_SCALAR_ROWS (extern_abi.h), and
 * every switch over velo_extern_ctype_t names each non-scalar SHAPE
 * explicitly with no `default:` -- a new enumerator is a -Wswitch error here,
 * not a silent fall into an int64 arm. --- */

/* The one name lookup: the rows' NAME column, then (with @p aliases) the
 * alias spellings (`float`, `None`). */
static int
extern_name_ctype(const char *name, uint32_t len, bool aliases)
{
    static const struct {
        const char *n;
        velo_extern_ctype_t ct;
        bool alias;
    } tbl[] = {
#define EXTERN_NAME_ROW(ID, NAME, C, FFI, SIZE, VK, FIXED, POS)                \
    {NAME, VELO_EXTERN_##ID, false},
#define EXTERN_NAME_ALIAS(NAME, ID) {NAME, VELO_EXTERN_##ID, true},
        VELO_EXTERN_SCALAR_ROWS(EXTERN_NAME_ROW)
            VELO_EXTERN_NAME_ALIASES(EXTERN_NAME_ALIAS)
#undef EXTERN_NAME_ALIAS
#undef EXTERN_NAME_ROW
    };
    for (size_t i = 0; i < sizeof(tbl) / sizeof(tbl[0]); i++) {
        if ((aliases || !tbl[i].alias) && strlen(tbl[i].n) == len &&
            memcmp(tbl[i].n, name, len) == 0) {
            return (int)tbl[i].ct;
        }
    }
    return VELO_EXTERN_NOT_SCALAR;
}

int
velo_lang_extern_scalar_ctype(const char *name, uint32_t len)
{
    return extern_name_ctype(name, len, true);
}

bool
velo_lang_extern_ctype_is_float(velo_extern_ctype_t ct)
{
    switch (ct) {
#define EXTERN_IS_FLOAT_ROW(ID, NAME, C, FFI, SIZE, VK, FIXED, POS)            \
    case VELO_EXTERN_##ID:                                                     \
        return VELO_EXTERN_VK_##VK##_IS_FLOAT != 0;
        /* One arm per row; rows of one value kind answer alike. */
        // NOLINTNEXTLINE(bugprone-branch-clone)
        VELO_EXTERN_SCALAR_ROWS(EXTERN_IS_FLOAT_ROW)
#undef EXTERN_IS_FLOAT_ROW
#define EXTERN_SHAPE_ARM(ID) case VELO_EXTERN_##ID:
        VELO_EXTERN_SHAPES(EXTERN_SHAPE_ARM)
#undef EXTERN_SHAPE_ARM
        return false;
    }
    return false;
}

const char *
velo_lang_extern_ctype_c_name(velo_extern_ctype_t ct)
{
    switch (ct) {
#define EXTERN_C_NAME_ROW(ID, NAME, C, FFI, SIZE, VK, FIXED, POS)              \
    case VELO_EXTERN_##ID:                                                     \
        return #C;
        VELO_EXTERN_SCALAR_ROWS(EXTERN_C_NAME_ROW)
#undef EXTERN_C_NAME_ROW
#define EXTERN_SHAPE_ARM(ID) case VELO_EXTERN_##ID:
        VELO_EXTERN_SHAPES(EXTERN_SHAPE_ARM)
#undef EXTERN_SHAPE_ARM
        return NULL;
    }
    return NULL;
}

const char *
velo_lang_extern_ctype_velo_c_name(velo_extern_ctype_t ct)
{
    switch (ct) {
#define EXTERN_VELO_C_ROW(ID, NAME, C, FFI, SIZE, VK, FIXED, POS)              \
    case VELO_EXTERN_##ID:                                                     \
        return VELO_EXTERN_VK_##VK##_VELO_C;
        /* One arm per row; rows of one value kind answer alike. */
        // NOLINTNEXTLINE(bugprone-branch-clone)
        VELO_EXTERN_SCALAR_ROWS(EXTERN_VELO_C_ROW)
#undef EXTERN_VELO_C_ROW
#define EXTERN_SHAPE_ARM(ID) case VELO_EXTERN_##ID:
        VELO_EXTERN_SHAPES(EXTERN_SHAPE_ARM)
#undef EXTERN_SHAPE_ARM
        return NULL;
    }
    return NULL;
}

bool
velo_lang_extern_int_wraps(velo_extern_ctype_t ct, int64_t v, char *buf,
                           size_t buf_len)
{
    /* One arm per row: an INT-kind fixed-width row converts @p v through its
     * own C type and compares the round trip. Signedness is the C TYPE's
     * (`u8`..`u64`, `c_ulong`): a negative value never fits an unsigned row,
     * which `u64`'s int64 round trip alone cannot see. */
    switch (ct) {
#define EXTERN_WRAPS_ROW(ID, NAME, C, FFI, SIZE, VK, FIXED, POS)               \
    case VELO_EXTERN_##ID: {                                                   \
        if (!(VELO_EXTERN_VK_##VK##_IS_INT && (FIXED))) {                      \
            return false;                                                      \
        }                                                                      \
        bool is_unsigned = (C) - 1 > (C)0;                                     \
        C c = (C)v;                                                            \
        if ((int64_t)c == v && (v >= 0 || !is_unsigned)) {                     \
            return false;                                                      \
        }                                                                      \
        if (is_unsigned) {                                                     \
            (void)snprintf(buf, buf_len, "%llu", (unsigned long long)c);       \
        } else {                                                               \
            (void)snprintf(buf, buf_len, "%lld", (long long)c);                \
        }                                                                      \
        return true;                                                           \
    }
        VELO_EXTERN_SCALAR_ROWS(EXTERN_WRAPS_ROW)
#undef EXTERN_WRAPS_ROW
#define EXTERN_SHAPE_ARM(ID) case VELO_EXTERN_##ID:
        VELO_EXTERN_SHAPES(EXTERN_SHAPE_ARM)
#undef EXTERN_SHAPE_ARM
        return false;
    }
    return false;
}

bool
velo_lang_extern_out_type(const velo_ast_node_t *ty,
                          const velo_ast_node_t **inner)
{
    if (inner != NULL) {
        *inner = NULL;
    }
    /* `ty->a == NULL` is the UNQUALIFIED test, and it is what keeps this in
     * step with the checker: ty_from_annotation's `Out` arm sits inside the
     * `qmod < 0` builtin-name guard, so a module-qualified `mod.Out` is a
     * member lookup there. Without this the binder would read one as the out
     * marker while the checker did not — masked today only because the lookup
     * fails first. */
    if (ty == NULL || ty->a != NULL || ty->text_len != 3 ||
        memcmp(ty->text, "Out", 3) != 0) {
        return false;
    }
    if (inner != NULL && ty->items.count == 1) {
        *inner = ty->items.items[0];
    }
    return true;
}

bool
velo_lang_extern_emit_type(const velo_ast_node_t *ty,
                           const velo_ast_node_t **inner)
{
    if (inner != NULL) {
        *inner = NULL;
    }
    /* The same unqualified test as the Out predicate above, for the same
     * checker-alignment reason. */
    if (ty == NULL || ty->a != NULL || ty->text_len != 4 ||
        memcmp(ty->text, "Emit", 4) != 0) {
        return false;
    }
    if (inner != NULL && ty->items.count == 1) {
        *inner = ty->items.items[0];
    }
    return true;
}

bool
velo_lang_extern_u8_array_type(const velo_ast_node_t *ty)
{
    /* Unlike Out[T]/Emit[T] above (any inner T, returned through
     * `inner`), this checks a SPECIFIC inner name: `u8` is `@extern`-only
     * (unresolvable via ty_from_annotation) and the ONE element width
     * T-CAP c admits today, so there is no `inner` to hand back — the
     * shape itself is the whole answer. ONE definition (review
     * Should-fix: typecheck.c, compiler.c and codegen.c each kept their
     * own copy, and the copies had already drifted — codegen.c's was
     * missing the `text != NULL` guard the other two carried), read by
     * all three the same way `velo_lang_extern_out_type` and
     * `velo_lang_extern_emit_type` already are. */
    return ty != NULL && ty->text_len == 4 &&
           memcmp(ty->text, "List", 4) == 0 && ty->items.count == 1 &&
           ty->items.items[0] != NULL && ty->items.items[0]->text != NULL &&
           ty->items.items[0]->text_len == 2 &&
           memcmp(ty->items.items[0]->text, "u8", 2) == 0;
}

bool
velo_lang_extern_u8_buf_type(const velo_ast_node_t *ty)
{
    /* `Array[U8]` and nothing else: ONE item (the dtype), so `Array[U8, 64]`
     * -- a DIFFERENT type, fixed-length -- is not matched here. It does not
     * need to be: a fixed-length array already passes where `Array[U8]` is
     * declared (README's Array section), so every buffer still crosses while
     * the boundary keeps a single spelling to agree on. */
    return ty != NULL && ty->text != NULL && ty->text_len == 5 &&
           memcmp(ty->text, "Array", 5) == 0 && ty->items.count == 1 &&
           ty->items.items[0] != NULL && ty->items.items[0]->text != NULL &&
           ty->items.items[0]->text_len == 2 &&
           memcmp(ty->items.items[0]->text, "U8", 2) == 0;
}

bool
velo_lang_extern_array_ptr_type(const velo_ast_node_t *ty, int *dtype)
{
    /* `Array[<dtype>]` and nothing else: ONE item, so `Array[F32, 8]` (a
     * fixed-length type, which already passes where `Array[F32]` is
     * declared) and every `Tensor[...]` are not matched -- the checker names
     * them. The element is a DTYPE name: the dtype table is the whole set of
     * numeric storage formats, so "non-numeric" cannot match. */
    if (ty == NULL || ty->text == NULL || ty->text_len != 5 ||
        memcmp(ty->text, "Array", 5) != 0 || ty->items.count != 1 ||
        ty->items.items[0] == NULL || ty->items.items[0]->text == NULL) {
        return false;
    }
    const velo_ast_node_t *el = ty->items.items[0];
    for (int d = 0; d < VELO_DTYPE_LIMIT; d++) {
        const char *name = velo_dtype_name((velo_dtype_t)d);
        if (name != NULL && strlen(name) == el->text_len &&
            memcmp(name, el->text, el->text_len) == 0) {
            if (dtype != NULL) {
                *dtype = d;
            }
            return true;
        }
    }
    return false;
}

void
velo_lang_emit_ctx_fini(velo_lang_emit_ctx_t *ctx)
{
    if (ctx == NULL) {
        return;
    }
    if (ctx->host != NULL) {
        velo_chan_host_t *host = ctx->host;
        /* ABANDON-then-terminate-then-unregister-then-release. The
         * abandon is the load-bearing first step (review Blocker): the
         * TERMINATE only re-queues the host for a LATER engine tick,
         * and the caller frees the channel pool right after this fini
         * returns — without abandon, the host's pending retries and
         * terminate drain kept APPLYING against freed channels (ASan
         * heap-use-after-free, five sends into a Chan(1), both
         * backends). Abandoned, every later delivery is counted and
         * dropped, never dereferenced. Then: the signal wakes the
         * parked host into its terminate path; unregister stops new
         * routing; the release drops the ctx's creation reference (the
         * engine teardown's sweeps cover the never-ticked case). This
         * fini runs with the run's loops already quit — the documented
         * order. */
        velo_chan_host_abandon(host);
        (void)velo_task_signal(ctx->host_id, VELO_TASK_SIGNAL_TERMINATE);
        velo_task_unregister(ctx->host_id);
        velo_task_release(&host->header.base);
        ctx->host = NULL;
        ctx->host_id = 0;
    }
    for (size_t i = 0; i < ctx->nenvs; i++) {
        free(ctx->envs[i]);
    }
    free((void *)ctx->envs);
    ctx->envs = NULL;
    ctx->nenvs = 0;
    ctx->envs_cap = 0;
}

/* Lazily mint the run's chan host ON THE CALLING (home) scheduler's
 * thread — velo_task_register encodes the registering thread's
 * scheduler id, which is what routes the tier thread's sends here. The
 * ctx KEEPS the creation reference until its fini (a parked task must
 * be held by more than the ready queue — the scheduler asserts it). */
static velo_error_code_t
emit_ensure_host(velo_lang_emit_ctx_t *ctx, char *errbuf, size_t errcap)
{
    if (ctx->host != NULL) {
        return VELO_SUCCESS;
    }
    velo_scheduler_t *sched = velo_scheduler_self();
    if (sched == NULL) {
        snprintf(errbuf, errcap,
                 "@extern: an Emit registration needs a scheduler thread");
        return VELO_ERROR_LANG_RUNTIME;
    }
    velo_chan_host_t *host = calloc(1, sizeof *host);
    if (host == NULL) {
        snprintf(errbuf, errcap, "@extern: out of memory");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_chan_host_init(host, VELO_CHAN_HOST_TASK_TYPE);
    int id = velo_task_register(&host->header.base);
    if (id <= 0) {
        velo_task_destroy(&host->header.base);
        snprintf(errbuf, errcap, "@extern: the task registry is full");
        return VELO_ERROR_LANG_RUNTIME;
    }
    host->header.base.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(sched, &host->header.base);
    /* The ctx KEEPS the creation reference: a parked task must be held
     * by something besides the ready queue (the scheduler asserts it),
     * and the host parks on BLOCK_RECEIVE between events. Fini signals
     * terminate and then drops this reference. */
    ctx->host = host;
    ctx->host_id = id;
    return VELO_SUCCESS;
}

/* A run-owned envelope: recorded in the ctx (freed at fini, after the
 * run's loops quit) so the registration may outlive the call site. */
static velo_chan_host_emit_t *
emit_env_new(velo_lang_emit_ctx_t *ctx, struct velo_chan *chan, int64_t bits)
{
    if (ctx->nenvs == ctx->envs_cap) {
        size_t ncap = ctx->envs_cap == 0 ? 8 : ctx->envs_cap * 2;
        void **grown =
            (void **)realloc((void *)ctx->envs, ncap * sizeof *grown);
        if (grown == NULL) {
            return NULL;
        }
        ctx->envs = grown;
        ctx->envs_cap = ncap;
    }
    velo_chan_host_emit_t *env = calloc(1, sizeof *env);
    if (env == NULL) {
        return NULL;
    }
    env->sender_id = ctx->host_id; /* self-addressed header (documented:
                                      informational; routing is by the
                                      calling thread's scheduler) */
    env->host_id = ctx->host_id;
    env->chan = chan;
    env->bits = bits;
    env->ret_val = 1; /* G_SOURCE_CONTINUE — the 7a constant; a per-API
                         choice surface lands with the signals slice */
    ctx->envs[ctx->nenvs++] = env;
    return env;
}

bool
velo_lang_extern_decl_has_outs(const velo_ast_node_t *decl)
{
    if (decl == NULL) {
        return false;
    }
    for (size_t i = 0; i < decl->items.count; i++) {
        const velo_ast_node_t *p = decl->items.items[i];
        if (p->a != NULL && velo_lang_extern_out_type(p->a, NULL)) {
            return true;
        }
    }
    return false;
}

int
velo_lang_extern_ann_ctype(const velo_ast_node_t *ann, bool aliases)
{
    if (ann == NULL || ann->text == NULL || ann->a != NULL) {
        return VELO_EXTERN_NOT_SCALAR; /* a dotted name is the module's */
    }
    return extern_name_ctype(ann->text, ann->text_len, aliases);
}

bool
velo_lang_extern_ann_is_fixed_width(const velo_ast_node_t *ann)
{
    return ann != NULL && ann->text != NULL && ann->a == NULL &&
           velo_lang_extern_is_fixed_width_name(ann->text, ann->text_len);
}

bool
velo_lang_extern_is_fixed_width_name(const char *name, uint32_t len)
{
    static const char *const names[] = {
#define EXTERN_FIXED_NAME_ROW(ID, NAME, C, FFI, SIZE, VK, FIXED, POS)          \
    (FIXED) ? (NAME) : NULL,
        VELO_EXTERN_SCALAR_ROWS(EXTERN_FIXED_NAME_ROW)
#undef EXTERN_FIXED_NAME_ROW
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (names[i] != NULL && strlen(names[i]) == len &&
            memcmp(names[i], name, len) == 0) {
            return true;
        }
    }
    return false;
}

size_t
velo_lang_extern_ctype_size(velo_extern_ctype_t ct)
{
    switch (ct) {
#define EXTERN_SIZE_ROW(ID, NAME, C, FFI, SIZE, VK, FIXED, POS)                \
    case VELO_EXTERN_##ID:                                                     \
        return (SIZE);
        /* One arm per row; rows of one width answer alike. */
        // NOLINTNEXTLINE(bugprone-branch-clone)
        VELO_EXTERN_SCALAR_ROWS(EXTERN_SIZE_ROW)
#undef EXTERN_SIZE_ROW
#define EXTERN_SHAPE_ARM(ID) case VELO_EXTERN_##ID:
        VELO_EXTERN_SHAPES(EXTERN_SHAPE_ARM)
#undef EXTERN_SHAPE_ARM
        return 8; /* a pointer-sized slot (a view's str field, a handle) */
    }
    return 8;
}

unsigned
velo_lang_extern_ctype_positions(velo_extern_ctype_t ct)
{
    switch (ct) {
#define EXTERN_POS_ROW(ID, NAME, C, FFI, SIZE, VK, FIXED, POS)                 \
    case VELO_EXTERN_##ID:                                                     \
        return (POS);
        /* One arm per row; rows of one position set answer alike. */
        // NOLINTNEXTLINE(bugprone-branch-clone)
        VELO_EXTERN_SCALAR_ROWS(EXTERN_POS_ROW)
#undef EXTERN_POS_ROW
#define EXTERN_SHAPE_ARM(ID) case VELO_EXTERN_##ID:
        VELO_EXTERN_SHAPES(EXTERN_SHAPE_ARM)
#undef EXTERN_SHAPE_ARM
        return 0; /* a shape is not a row: its positions are its own rule */
    }
    return 0;
}

void
velo_lang_extern_layout_finish(velo_extern_struct_layout_t *layout)
{
    size_t off = 0;
    size_t align = 1;
    for (int i = 0; i < layout->nfields; i++) {
        size_t sz = velo_lang_extern_ctype_size(
            (velo_extern_ctype_t)layout->field_kinds[i]);
        off = (off + sz - 1) / sz * sz; /* round up to the field's alignment */
        layout->field_offsets[i] = (uint16_t)off;
        off += sz;
        if (sz > align) {
            align = sz;
        }
    }
    layout->size = (uint16_t)((off + align - 1) / align * align);
}

bool
velo_lang_extern_struct_model(const velo_ast_node_t *sdecl,
                              velo_extern_struct_layout_t *layout)
{
    if (sdecl->items.count > VELO_EXTERN_MAX_FIELDS) {
        return false;
    }
    memset(layout, 0, sizeof(*layout));
    layout->nfields = (uint8_t)sdecl->items.count;
    for (size_t j = 0; j < sdecl->items.count; j++) {
        const velo_ast_node_t *fld = sdecl->items.items[j];
        int ct = velo_lang_extern_ann_ctype(fld->a, true);
        if (ct == VELO_EXTERN_NOT_SCALAR) {
            return false;
        }
        layout->field_kinds[j] = (uint8_t)ct;
    }
    velo_lang_extern_layout_finish(layout);
    return true;
}

/* The slot kind a value unpacked from boundary ctype @p ct is stored by in a
 * result tuple: exactly the tag extern_unmarshal's return
 * switch and velo_lang_extern_unpack_scalar give it. */
static velo_lang_type_kind_t
extern_ctype_slot_kind(velo_extern_ctype_t ct)
{
    switch (ct) {
#define EXTERN_SLOT_ROW(ID, NAME, C, FFI, SIZE, VK, FIXED, POS)                \
    case VELO_EXTERN_##ID:                                                     \
        return VELO_LT_##VK;
        /* One arm per row; rows of one value kind answer alike. */
        // NOLINTNEXTLINE(bugprone-branch-clone)
        VELO_EXTERN_SCALAR_ROWS(EXTERN_SLOT_ROW)
#undef EXTERN_SLOT_ROW
    case VELO_EXTERN_HANDLE:
        return VELO_LT_HANDLE; /* the bare foreign pointer */
    case VELO_EXTERN_STRUCT_VAL:
        return VELO_LT_STRUCT;
    case VELO_EXTERN_STR:
        return VELO_LT_STRING;
    case VELO_EXTERN_VOID:
        return VELO_LT_NONE;
    case VELO_EXTERN_STRUCT_PTR:
    case VELO_EXTERN_STR_ARRAY:
    case VELO_EXTERN_U8_ARRAY:
    case VELO_EXTERN_U8_BUF:
    case VELO_EXTERN_ARRAY_LEN:
    case VELO_EXTERN_EMIT_FN:
    case VELO_EXTERN_EMIT_ENV:
    case VELO_EXTERN_ARRAY_PTR:
        /* Never a result or an out (checker-refused): the int arm the
         * former `default:` gave them, kept so the answer is unchanged. */
        return VELO_LT_INT;
    }
    return VELO_LT_INT;
}

void
velo_lang_extern_result_kinds_finish(velo_lang_extern_desc_t *desc)
{
    /* The SAME walk extern_unmarshal assembles the tuple by: the C result
     * first unless void, then each out in declaration order. */
    size_t nv = 0;
    if (desc->ret_kind != VELO_EXTERN_VOID) {
        desc->ret_tuple_kinds[nv++] =
            extern_ctype_slot_kind((velo_extern_ctype_t)desc->ret_kind);
    }
    for (int i = 0; i < desc->nparams && nv <= VELO_EXTERN_MAX_PARAMS; i++) {
        if ((desc->out_mask & (1u << (unsigned)i)) != 0) {
            desc->ret_tuple_kinds[nv++] =
                extern_ctype_slot_kind((velo_extern_ctype_t)desc->out_kinds[i]);
        }
    }
}

/* Pack / unpack one scalar by its ROW: the C type is the row's own token, so
 * `(C)` IS the narrowing native's prototype conversion performs (the
 * cross-check test compares the two). memcpy avoids any alignment /
 * strict-aliasing concern on the untyped buffer. Per value kind: */
#define EXTERN_PACK_INT(C, dest, v)                                            \
    do {                                                                       \
        C velo__x = (C)(v).as.i;                                               \
        memcpy((dest), &velo__x, sizeof velo__x);                              \
    } while (0)
#define EXTERN_PACK_FLOAT(C, dest, v)                                          \
    do {                                                                       \
        C velo__x = (C)(v).as.f;                                               \
        memcpy((dest), &velo__x, sizeof velo__x);                              \
    } while (0)
/* A bool param is BOOL-tagged (the checker types it bool): read .as.b, not
 * the union's int view. */
#define EXTERN_PACK_BOOL(C, dest, v)                                           \
    do {                                                                       \
        C velo__x = (v).as.b ? 1 : 0;                                          \
        memcpy((dest), &velo__x, sizeof velo__x);                              \
    } while (0)
#define EXTERN_UNPACK_INT(C, src)                                              \
    do {                                                                       \
        C velo__x;                                                             \
        memcpy(&velo__x, (src), sizeof velo__x);                               \
        return velo_lang_int((int64_t)velo__x);                                \
    } while (0)
#define EXTERN_UNPACK_FLOAT(C, src)                                            \
    do {                                                                       \
        C velo__x;                                                             \
        memcpy(&velo__x, (src), sizeof velo__x);                               \
        return velo_lang_float((double)velo__x);                               \
    } while (0)
/* Any nonzero C boolean is true (gboolean documents nonzero, not 1). */
#define EXTERN_UNPACK_BOOL(C, src)                                             \
    do {                                                                       \
        C velo__x;                                                             \
        memcpy(&velo__x, (src), sizeof velo__x);                               \
        return velo_lang_bool(velo__x != 0);                                   \
    } while (0)

void
velo_lang_extern_pack_scalar(void *dest, velo_extern_ctype_t ct,
                             velo_lang_value_t v)
{
    switch (ct) {
#define EXTERN_PACK_ROW(ID, NAME, C, FFI, SIZE, VK, FIXED, POS)                \
    case VELO_EXTERN_##ID:                                                     \
        EXTERN_PACK_##VK(C, dest, v);                                          \
        return;
        VELO_EXTERN_SCALAR_ROWS(EXTERN_PACK_ROW)
#undef EXTERN_PACK_ROW
#define EXTERN_SHAPE_ARM(ID) case VELO_EXTERN_##ID:
        VELO_EXTERN_SHAPES(EXTERN_SHAPE_ARM)
#undef EXTERN_SHAPE_ARM
        /* No admitted field / out is a shape: the int64 copy the former
         * `default:` made, kept so nothing changes if one ever arrives. */
        EXTERN_PACK_INT(int64_t, dest, v);
        return;
    }
}

velo_lang_value_t
velo_lang_extern_unpack_scalar(const void *src, velo_extern_ctype_t ct)
{
    switch (ct) {
#define EXTERN_UNPACK_ROW(ID, NAME, C, FFI, SIZE, VK, FIXED, POS)              \
    case VELO_EXTERN_##ID:                                                     \
        EXTERN_UNPACK_##VK(C, src);
        VELO_EXTERN_SCALAR_ROWS(EXTERN_UNPACK_ROW)
#undef EXTERN_UNPACK_ROW
#define EXTERN_SHAPE_ARM(ID) case VELO_EXTERN_##ID:
        VELO_EXTERN_SHAPES(EXTERN_SHAPE_ARM)
#undef EXTERN_SHAPE_ARM
        EXTERN_UNPACK_INT(int64_t, src);
    }
    EXTERN_UNPACK_INT(int64_t, src);
}
#undef EXTERN_UNPACK_BOOL
#undef EXTERN_UNPACK_FLOAT
#undef EXTERN_UNPACK_INT
#undef EXTERN_PACK_BOOL
#undef EXTERN_PACK_FLOAT
#undef EXTERN_PACK_INT

size_t
velo_lang_extern_arg_kinds(const velo_lang_extern_desc_t *desc,
                           velo_lang_type_kind_t *out)
{
    /* Each C parameter that consumes a velo argument (the plan's velo_arg,
     * copied into velo_args) gives that argument's kind; the rest -- an out,
     * an EMIT_ENV, an ARRAY_LEN -- are supplied by the callee / the
     * marshaller. */
    size_t n = 0;
    size_t written = 0;
    for (int i = 0; i < desc->nparams; i++) {
        unsigned va = desc->velo_args[i];
        if (va >= VELO_EXTERN_MAX_PARAMS) {
            continue; /* VELO_EXTERN_NO_VELO_ARG */
        }
        velo_lang_type_kind_t k = VELO_LT_INT;
        switch ((velo_extern_ctype_t)desc->param_kinds[i]) {
        case VELO_EXTERN_HANDLE:
            k = VELO_LT_HANDLE; /* the bare foreign pointer (slot.h) */
            break;
        case VELO_EXTERN_STRUCT_PTR:
        case VELO_EXTERN_STRUCT_VAL:
            k = VELO_LT_STRUCT;
            break;
        case VELO_EXTERN_STR:
            k = VELO_LT_STRING;
            break;
        case VELO_EXTERN_U8_BUF:    /* an `Array[U8]` by address */
        case VELO_EXTERN_ARRAY_PTR: /* an `Array[T]` by address */
            k = VELO_LT_ARRAY;
            break;
        case VELO_EXTERN_STR_ARRAY:
        case VELO_EXTERN_U8_ARRAY:
        case VELO_EXTERN_EMIT_FN: /* the (Chan[T], T) pair: a tuple */
            k = VELO_LT_LIST;
            break;
            /* Every scalar row: its value kind (INT / FLOAT / BOOL). */
#define EXTERN_ARGK_ROW(ID, NAME, C, FFI, SIZE, VK, FIXED, POS)                \
    case VELO_EXTERN_##ID:                                                     \
        k = VELO_LT_##VK;                                                      \
        break;
            // NOLINTNEXTLINE(bugprone-branch-clone)
            VELO_EXTERN_SCALAR_ROWS(EXTERN_ARGK_ROW)
#undef EXTERN_ARGK_ROW
        case VELO_EXTERN_VOID:
        case VELO_EXTERN_ARRAY_LEN:
        case VELO_EXTERN_EMIT_ENV:
            /* Never a velo argument (VELO_EXTERN_NO_VELO_ARG there): the int
             * the former `default:` gave them. */
            k = VELO_LT_INT;
            break;
        }
        out[va] = k;
        written++;
        if ((size_t)va + 1 > n) {
            n = (size_t)va + 1;
        }
    }
    assert(written == n); /* the plan numbers velo arguments densely */
    (void)written;
    return n;
}

#ifdef VELO_LANG_HAVE_FFI
#include <ffi.h>

#include "velo/core/dynlib.h"
#include "velo/lang/list.h"   /* velo_lang_list: an out-param result tuple */
#include "velo/lang/slot.h"   /* velo_lang_slot_is_cell (a handle position) */
#include "velo/lang/string.h" /* velo_lang_string + pool for a str param/return */
#include "velo/lang/struct.h" /* velo_lang_struct_get/_set (struct-ptr args) */

/* Bytes allocated past a modelled `@extern` struct's size when the VM packs
 * one for a call (see the VELO_EXTERN_STRUCT_PTR arm of the marshal): room
 * for the trailing members a C library's real struct carries beyond the
 * modelled prefix. 256 covers every libc `struct tm` / `struct stat`-class
 * tail by a wide margin. Prefix modelling is sound only BY POINTER: a
 * by-value struct RETURN is classified by the modelled ffi_type, so a
 * prefix model there is an ABI mismatch slack cannot fix (DEC-569-6: illegal;
 * native asserts sizeof, codegen_extern.c emit_extern_layout_asserts).
 * Unpinned — the overflow it closes is invisible to ASan (libc is
 * uninstrumented). */
#define VELO_EXTERN_STRUCT_SLACK 256

/* The lazily-built half of a descriptor: the resolved library + symbol and the
 * prepared libffi call interface. `arg_types` is pointed at by `cif`, so it
 * must live as long as `cif` — hence it lives here, beside it. */
typedef struct {
    velo_dynlib_t lib_handle;
    void (*fn)(void);
    /* free= (T-CAP a): the transfer-full releaser, resolved from the
     * SAME lib handle; NULL when the binding declares none. Called
     * directly as void(void *) — a fixed signature needs no libffi. */
    void (*free_fn)(void *);
    ffi_cif cif;
    ffi_type *arg_types[VELO_EXTERN_MAX_PARAMS];
    /* For a struct-by-value return: the FFI_TYPE_STRUCT descriptor and its
     * NULL-terminated element list, both pointed at by `cif`, so they live
     * here beside it. Unused (zeroed) for a scalar/handle/str/void return. */
    ffi_type ret_struct_type;
    ffi_type *ret_elements[VELO_EXTERN_MAX_FIELDS + 1];
} extern_cache_t;

static ffi_type *
ffi_type_for(velo_extern_ctype_t kind)
{
    switch (kind) {
#define EXTERN_FFI_ROW(ID, NAME, C, FFI, SIZE, VK, FIXED, POS)                 \
    case VELO_EXTERN_##ID:                                                     \
        return &ffi_type_##FFI;
        VELO_EXTERN_SCALAR_ROWS(EXTERN_FFI_ROW)
#undef EXTERN_FFI_ROW
    case VELO_EXTERN_HANDLE:
    case VELO_EXTERN_STRUCT_PTR: /* a native struct is passed by pointer */
    case VELO_EXTERN_STR:        /* a str is a `const char *` */
    case VELO_EXTERN_STR_ARRAY:  /* a List[str] is a `char *[]` (T-CAP b) */
    case VELO_EXTERN_U8_BUF:     /* an Array[U8] is a WRITABLE `uint8_t *` */
    case VELO_EXTERN_ARRAY_PTR:  /* an Array[T]'s storage, by address */
    case VELO_EXTERN_U8_ARRAY:   /* a List[u8] is a `uint8_t *` (T-CAP c) */
    case VELO_EXTERN_EMIT_FN:    /* the runtime callback stub (GI 7a) */
    case VELO_EXTERN_EMIT_ENV:   /* …and its run-owned envelope */
        return &ffi_type_pointer;
    case VELO_EXTERN_ARRAY_LEN: /* the auto-supplied length: fixed at
                                    `gsize` width (T-CAP c) */
        return &ffi_type_uint64;
    case VELO_EXTERN_VOID:
    case VELO_EXTERN_STRUCT_VAL: /* built per descriptor (FFI_TYPE_STRUCT)
                                    by the caller, never from here */
        return &ffi_type_void;
    }
    return &ffi_type_void;
}

size_t
velo_lang_extern_ctype_ffi_size(velo_extern_ctype_t ct)
{
    return ffi_type_for(ct)->size;
}

/* Open the library an `@extern[lib=...]` names: a logical alias ("m"/"c") is
 * tried against each platform candidate, anything else opens as a path. Returns
 * NULL with @p errbuf filled.
 *
 * The diagnostic is why this loop lives here rather than behind a shim in
 * dynlib: velo_dynlib_error() reports only the MOST RECENT failure, so a naive
 * loop would report the last candidate and tell a user whose libm.so.6 is
 * missing that "libm.so: invalid ELF header" — the linker-script confusion the
 * alias exists to spare them. Keep the FIRST candidate's error (it names the
 * library the platform is expected to have) and list what was tried. */
static velo_dynlib_t
extern_open_lib(const char *spec, char *errbuf, size_t errcap)
{
    const char *const *candidates = velo_dynlib_lib_candidates(spec);
    if (candidates == NULL) {
        velo_dynlib_t lib = velo_dynlib_open(spec); /* not an alias: a path */
        if (lib == NULL) {
            const char *err = velo_dynlib_error();
            snprintf(errbuf, errcap, "@extern: cannot open library '%s' (%s)",
                     spec, err != NULL ? err : "unknown error");
        }
        return lib;
    }
    /* A copy the process already loaded first: the VM and the native code
     * it calls must share one library, not each find their own. */
    velo_dynlib_t loaded = velo_dynlib_open_first_loaded(candidates);
    if (loaded != NULL) {
        return loaded;
    }
    char first_err[160] = {0};
    char tried[64] = {0};
    size_t used = 0;
    for (size_t i = 0; candidates[i] != NULL; i++) {
        velo_dynlib_t lib = velo_dynlib_open(candidates[i]);
        if (lib != NULL) {
            return lib;
        }
        if (i == 0) {
            const char *err = velo_dynlib_error();
            snprintf(first_err, sizeof(first_err), "%s",
                     err != NULL ? err : "unknown error");
        }
        int w = snprintf(tried + used, sizeof(tried) - used, "%s%s",
                         i > 0 ? ", " : "", candidates[i]);
        if (w > 0 && (size_t)w < sizeof(tried) - used) {
            used += (size_t)w;
        }
    }
    /* The error comes BEFORE the candidate list: errbuf is only
     * VELO_LANG_EVAL_ERROR_MAX, and a long dlerror (a GLIBC version mismatch,
     * say) overruns it. Whichever field is last is the one truncation eats, and
     * the candidate list is the affordable loss — it is fixed per alias and
     * documented, while the error is the part that cannot be reconstructed. */
    snprintf(errbuf, errcap,
             "@extern: cannot open library '%s' (%s) (tried %s)", spec,
             first_err, tried);
    return NULL;
}

/* Resolve the library + symbol and prepare the call interface, caching them on
 * @p desc. Runs once, on the first call. */
static velo_error_code_t
extern_prepare(velo_lang_extern_desc_t *desc, char *errbuf, size_t errcap)
{
    extern_cache_t *c = calloc(1, sizeof(*c));
    if (c == NULL) {
        snprintf(errbuf, errcap, "@extern: out of memory");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    c->lib_handle = extern_open_lib(desc->lib, errbuf, errcap);
    if (c->lib_handle == NULL) {
        free(c);
        return VELO_ERROR_LANG_RUNTIME;
    }
    void *sym = velo_dynlib_symbol(c->lib_handle, desc->symbol);
    if (sym == NULL) {
        /* desc->lib is NULL for a host-process binding (no lib=); name the host
         * rather than pass NULL to "%s" (undefined behaviour). */
        snprintf(errbuf, errcap, "@extern: symbol '%s' not found in %s",
                 desc->symbol,
                 desc->lib != NULL ? desc->lib : "the host process");
        velo_dynlib_close(c->lib_handle);
        free(c);
        return VELO_ERROR_LANG_RUNTIME;
    }
    /* dlsym yields an object pointer that is really a function pointer; copy
     * the bits rather than cast (the direct cast is not valid ISO C). The
     * &c->fn / &sym operands are multi-level pointers, so cast to (const) void
     * * explicitly for memcpy. */
    memcpy((void *)&c->fn, (const void *)&sym, sizeof(sym));
    if (desc->free_symbol != NULL) {
        /* Resolve through the DEFAULT namespace first, the lib handle as
         * the fallback — the ORDER is load-bearing twice over. The
         * stronger reason is BACKEND PARITY: the native backend's
         * emitted `free(...)` is resolved by the ordinary loader, where
         * global interposition applies, and this order makes the VM
         * agree with it. The measured reason: a releaser like "free" is
         * subject to interposition (an LD_PRELOAD wrapper, a
         * sanitizer's interceptor), and dlsym on the freshly-dlopened
         * lib handle BYPASSES it — under ASan the interposed strdup's
         * allocation met raw glibc free and aborted with heap
         * corruption. A lib-private releaser (PQfreemem) is not in the
         * default namespace (no RTLD_GLOBAL) and takes the fallback.
         * RESIDUAL corner, named not fixed: the CALL symbol resolves
         * lib-handle-first while the releaser resolves default-first,
         * so a library present TWICE (statically linked into the host
         * AND dlopened) could pair an allocation from one copy with the
         * other copy's releaser. */
        void *fsym = NULL;
        velo_dynlib_t host = velo_dynlib_open(NULL);
        if (host != NULL) {
            fsym = velo_dynlib_symbol(host, desc->free_symbol);
            velo_dynlib_close(host);
        }
        if (fsym == NULL) {
            fsym = velo_dynlib_symbol(c->lib_handle, desc->free_symbol);
        }
        if (fsym == NULL) {
            snprintf(errbuf, errcap,
                     "@extern: free= symbol '%s' not found in the default "
                     "namespace or %s",
                     desc->free_symbol,
                     desc->lib != NULL ? desc->lib : "the host process");
            velo_dynlib_close(c->lib_handle);
            free(c);
            return VELO_ERROR_LANG_RUNTIME;
        }
        memcpy((void *)&c->free_fn, (const void *)&fsym, sizeof(fsym));
    }
    for (int i = 0; i < desc->nparams; i++) {
        c->arg_types[i] =
            ffi_type_for((velo_extern_ctype_t)desc->param_kinds[i]);
    }
    /* A struct-by-value return needs a per-descriptor FFI_TYPE_STRUCT built
     * from the returned struct's field kinds; libffi computes its ABI size and
     * offsets from the (NULL-terminated) element list. Otherwise the return is
     * a scalar/handle/str/void whose ffi_type is a shared singleton. */
    ffi_type *ret_type = ffi_type_for((velo_extern_ctype_t)desc->ret_kind);
    if (desc->ret_kind == VELO_EXTERN_STRUCT_VAL) {
        const velo_extern_struct_layout_t *L = desc->ret_layout;
        assert(L != NULL); /* a STRUCT_VAL return always carries its layout */
        for (int j = 0; j < L->nfields; j++) {
            c->ret_elements[j] =
                ffi_type_for((velo_extern_ctype_t)L->field_kinds[j]);
        }
        c->ret_elements[L->nfields] = NULL;
        c->ret_struct_type.type = FFI_TYPE_STRUCT;
        c->ret_struct_type.elements = c->ret_elements;
        ret_type = &c->ret_struct_type;
    }
    if (ffi_prep_cif(&c->cif, FFI_DEFAULT_ABI, (unsigned)desc->nparams,
                     ret_type, c->arg_types) != FFI_OK) {
        snprintf(errbuf, errcap, "@extern: cannot prepare the call to '%s'",
                 desc->symbol);
        velo_dynlib_close(c->lib_handle);
        free(c);
        return VELO_ERROR_LANG_RUNTIME;
    }
    /* PUBLISH: a release CAS, because two placed children on
     * different cores can first-call this binding at once (extern_ffi.h).
     * The loser throws its own build away — the winner's is as good — and
     * nothing is ever half-published: the cif is complete before the
     * store, and every reader acquire-loads the pointer. */
    void *expected = NULL;
    if (!atomic_compare_exchange_strong_explicit(&desc->cache, &expected, c,
                                                 memory_order_release,
                                                 memory_order_acquire)) {
        velo_dynlib_close(c->lib_handle);
        free(c);
    }
    return VELO_SUCCESS;
}

/* Prepare @p desc on its first call (extern_prepare), on the thread that
 * makes the call: the caller's for a sync or noreturn call, the tier
 * thread's for a complex one (extern_job_run). */
static velo_error_code_t
extern_ensure_prepared(velo_lang_extern_desc_t *desc, char *errbuf,
                       size_t errcap)
{
    if (atomic_load_explicit(&desc->cache, memory_order_acquire) != NULL) {
        return VELO_SUCCESS;
    }
    return extern_prepare(desc, errbuf, errcap);
}

/* --- the marshal / raw-call / unmarshal SPLIT (scheduler-scale S6b) --------
 *
 * ONE marshal spelling serves the sync path AND the dispatched runtime=
 * path, whose raw call runs on a DEDICATED tier thread. The buffers live
 * in an extern_callbuf_t so a dispatched job can carry them across
 * threads; the tier thread touches ONLY extern_ensure_prepared (a complex
 * call's first-call load) and extern_raw_call, neither of which reads the
 * VM's pools — marshalling and unmarshalling stay on the CALLER's thread,
 * because they read and write the VM's pools (string/struct/list), which
 * are single-threaded by construction. */

typedef union extern_arg_slot {
    int8_t i8;
    int16_t i16;
    int32_t i32;
    int64_t i64;
    uint8_t u8;
    uint16_t u16;
    uint32_t u32;
    uint64_t u64;
    float f32;
    double f64;
    void *p;
} extern_arg_slot_t;

typedef struct extern_callbuf {
    extern_arg_slot_t slots[VELO_EXTERN_MAX_PARAMS];
    void *argp[VELO_EXTERN_MAX_PARAMS];
    /* Per-struct-ptr param: a C-layout buffer holding the packed struct,
     * whose address is the argument. NULL for a scalar/handle param;
     * freed after the call (its writes unpacked back first). */
    void *bufs[VELO_EXTERN_MAX_PARAMS];
    /* Scratch for each `Out[T]`: the C object the callee WRITES, whose
     * ADDRESS is the argument. Zeroed, so an out the callee leaves
     * untouched reads back as NULL / 0 rather than as garbage. */
    extern_arg_slot_t outbuf[VELO_EXTERN_MAX_PARAMS];
    /* The return buffer: an integer return smaller than ffi_arg comes
     * back promoted to ffi_arg (sign/zero-extended per signedness), so
     * reading it as int64 is correct; a float/double return is written
     * as itself; a pointer as itself. (A u64 above 2^63 wraps to a
     * negative velo int — a documented Phase-2 boundary limit.) */
    union {
        ffi_arg a;
        int64_t i;
        float f32;
        double f64;
        void *p;
    } ret;
    void *ret_struct_buf; /* struct-by-value return's own buffer */
    void *rvalue;         /* &ret, or ret_struct_buf */
    /* An Emit pair's envelope, stashed by the FN arm for the ENV slot
     * that follows it. CTX-OWNED (the run frees it at fini — the
     * registration outlives this call), so extern_callbuf_free must
     * never touch it. */
    void *emit_env;
} extern_callbuf_t;

/* Free what a callbuf owns. nparams, NOT the velo arity: bufs[] is
 * C-PARAMETER indexed, and with an `Out[T]` the velo arity is the
 * smaller of the two (the recorded cursor lesson — this helper replaces
 * the four inline cleanup loops that each had to restate it). */
static void
extern_callbuf_free(const velo_lang_extern_desc_t *desc, extern_callbuf_t *cb)
{
    for (int i = 0; i < desc->nparams; i++) {
        free(cb->bufs[i]);
        cb->bufs[i] = NULL;
    }
    free(cb->ret_struct_buf);
    cb->ret_struct_buf = NULL;
}

static velo_error_code_t
extern_marshal(velo_lang_extern_desc_t *desc, const velo_lang_value_t *args,
               int argc, extern_callbuf_t *cb, velo_lang_emit_ctx_t *emit,
               struct velo_lang_string_pool *strpool, char *errbuf,
               size_t errcap)
{
    memset(cb, 0, sizeof(*cb));
    /* The velo-facing arity: the C arity MINUS the outs (supplied by the
     * callee) MINUS one per Emit pair (the FN slot's (Chan[T], T) pair
     * argument covers both C parameters) MINUS one per counted-array pair
     * (T-CAP c: the ARRAY_LEN slot is auto-supplied, not pushed) — the
     * desc's ONE count, shared with the compiler's argc emission. */
    if (argc != desc->nparams - desc->nouts - desc->nemits - desc->narraylens) {
        snprintf(errbuf, errcap, "@extern: '%s' takes %u argument(s), got %d",
                 desc->symbol,
                 (unsigned)(desc->nparams - desc->nouts - desc->nemits -
                            desc->narraylens),
                 argc);
        return VELO_ERROR_LANG_RUNTIME;
    }
    /* Marshal each velo value into a C argument slot sized to its boundary
     * type: a velo int narrows to the C integer width, a velo float to
     * float/double, an opaque handle to a pointer. ffi_call reads each
     * through the pointer array, using the width from the prepared cif.
     * `i` walks the C parameters; the velo argument each consumes is the
     * plan's (desc->velo_args) -- no second cursor
     * re-derived from the slot kinds. */
    /* T-CAP c: the PRECEDING VELO_EXTERN_U8_ARRAY slot's own list count,
     * consumed by the VELO_EXTERN_ARRAY_LEN slot that always immediately
     * follows it (the checker's array_len= pairing guarantees the
     * adjacency — see the enum doc). */
    int64_t pending_array_len = 0;
    for (int i = 0; i < desc->nparams; i++) {
        if (desc->out_mask & (1u << (unsigned)i)) {
            cb->slots[i].p = &cb->outbuf[i];
            cb->argp[i] = &cb->slots[i];
            continue;
        }
        if (desc->param_kinds[i] == VELO_EXTERN_EMIT_ENV) {
            /* The Emit pair's second C slot: the envelope the FN arm just
             * built (the desc builder emits ENV immediately after FN).
             * Consumes NO velo argument (VELO_EXTERN_NO_VELO_ARG), so
             * this must not read `args[]`. */
            cb->slots[i].p = cb->emit_env;
            cb->argp[i] = &cb->slots[i];
            continue;
        }
        if (desc->param_kinds[i] == VELO_EXTERN_ARRAY_LEN) {
            /* T-CAP c: auto-computed from the U8_ARRAY arm just below —
             * consumes NO velo argument, exactly like EMIT_ENV above. */
            cb->slots[i].u64 = (uint64_t)pending_array_len;
            cb->argp[i] = &cb->slots[i];
            continue;
        }
        int a = (int)desc->velo_args[i];
        if (a >= argc) { /* unreachable: the plan numbers every other slot
                            densely below the arity checked above */
            extern_callbuf_free(desc, cb);
            snprintf(errbuf, errcap,
                     "internal: @extern '%s': C argument %d names velo "
                     "argument %d of %d",
                     desc->symbol, i, a, argc);
            return VELO_ERROR_LANG_RUNTIME;
        }
        int64_t vi = args[a].as.i; /* an integer boundary reads the int value */
        velo_extern_ctype_t kind = (velo_extern_ctype_t)desc->param_kinds[i];
        switch (kind) {
        case VELO_EXTERN_HANDLE:
            cb->slots[i].p = args[a].as.handle;
            break;
        case VELO_EXTERN_STR_ARRAY: {
            if (desc->runtime != VELO_LANG_EXTERN_RT_INLINE) {
                /* The array's BYTES are borrowed from the caller's
                 * pools, and a dispatched caller may ABANDON at a
                 * Domain deadline and unwind them under the tier
                 * thread (the free= borrow lesson). Deep-copying a
                 * whole string array is the future answer; v1 refuses
                 * loudly. */
                extern_callbuf_free(desc, cb);
                snprintf(errbuf, errcap,
                         "@extern: '%s': a List[str] argument cannot cross "
                         "a runtime= dispatch yet",
                         desc->symbol);
                return VELO_ERROR_LANG_RUNTIME;
            }
            /* Build a NULL-terminated `char *[]` from the velo list
             * (T-CAP b). The ARRAY is owned — it rides bufs[i], freed
             * by extern_callbuf_free like a struct-ptr's pack buffer —
             * while the BYTES are borrowed from the list's strings: the
             * inline call is synchronous, so the pools outlive it (the
             * dispatched kinds DECLINE this shape in their signature
             * authorities for exactly the reason free= documented — a
             * borrow must not outlive an abandoning caller). A NULL
             * velo list marshals as an empty array, mirroring the
             * NULL-str-is-"" convention. */
            /* Non-optional by the checker (a None cannot reach a
             * List[str] value), so no NULL-list arm — matching the
             * native wrapper, which dereferences its list unguarded
             * under the same contract (review: the two sides stated
             * different contracts). */
            const struct velo_lang_list *xs = args[a].as.list;
            size_t n = velo_lang_list_len(xs);
            char **arr = (char **)malloc((n + 1) * sizeof(*arr));
            if (arr == NULL) {
                extern_callbuf_free(desc, cb);
                snprintf(errbuf, errcap, "@extern: out of memory");
                return VELO_ERROR_OUT_OF_MEMORY;
            }
            for (size_t k = 0; k < n; k++) {
                const struct velo_lang_string *es =
                    velo_lang_list_get_payload(xs, k).as.str;
                /* A C `char **` parameter: the callee borrows the bytes
                 * read-only, as it always has (the cast is the ABI's). */
                const char *cs =
                    es != NULL ? velo_lang_string_cstr(strpool, es) : "";
                if (cs == NULL) {
                    extern_callbuf_free(desc, cb);
                    free((void *)arr);
                    snprintf(errbuf, errcap, "@extern: out of memory");
                    return VELO_ERROR_OUT_OF_MEMORY;
                }
                arr[k] = (char *)cs;
            }
            arr[n] = NULL;
            cb->bufs[i] = (void *)arr;
            cb->slots[i].p = (void *)arr;
            break;
        }
        case VELO_EXTERN_U8_BUF: {
            if (desc->runtime != VELO_LANG_EXTERN_RT_INLINE) {
                /* the pointer below is INTO the run's own
                 * array storage, and a dispatched job can outlive it. The
                 * checker refuses this declaration; this is the belt for a
                 * hand-built program. */
                extern_callbuf_free(desc, cb);
                snprintf(errbuf, errcap,
                         "@extern: '%s': a writable Array[U8] argument "
                         "cannot cross a runtime= dispatch (the job "
                         "outlives the caller's buffer)",
                         desc->symbol);
                return VELO_ERROR_LANG_RUNTIME;
            }
            /* G16 capability 2: BORROW the array's own storage
             * so the callee's writes land in the caller's buffer. Nothing is
             * allocated and nothing is freed -- `cb->bufs[i]` stays NULL,
             * which is exactly what the writeback loop below keys on to leave
             * this slot alone.
             *
             * A NON-CONTIGUOUS VIEW IS A FAULT, NOT A DEGRADE (never an empty
             * buffer). What crosses here is a bare `uint8_t *` and a length --
             * a promise that those `n` bytes are consecutive at that address --
             * and a strided view cannot keep it. Handing the callee 0 bytes
             * instead is a SILENT WRONG ANSWER: "no bytes moved" is
             * indistinguishable from a peer that sent nothing. So it takes the
             * same channel a bad argument takes anywhere else in this
             * marshaller (errbuf + a returned code, which vm.c turns into an
             * ordinary task fault at the call site's own position), and the C
             * backend's wrapper latches the same code. `str()` does the
             * opposite and COPIES through the strides -- it is a read, so the
             * correct value exists there.
             *
             * `offset` is in ELEMENTS and U8 is one byte wide, so the base is
             * a plain addition. The paired ARRAY_LEN slot reads
             * `pending_array_len`, set here. */
            const struct velo_lang_array *ab = args[a].as.array;
            velo_tensor_ref_t r;
            if (ab == NULL) {
                extern_callbuf_free(desc, cb);
                snprintf(errbuf, errcap,
                         "@extern: '%s' was given no buffer for its "
                         "'Array[U8]' argument",
                         desc->symbol);
                return VELO_ERROR_LANG_RUNTIME;
            }
            r.data = ab->data;
            r.shape = ab->shape;
            r.strides = ab->strides;
            r.off = ab->offset;
            r.dtype = ab->dtype;
            r.ndim = ab->ndim;
            if (!velo_tensor_ref_is_byte_block(&r)) {
                extern_callbuf_free(desc, cb);
                snprintf(errbuf, errcap, VELO_LANG_FAULT_EXTERN_STRIDED_BUF_FMT,
                         desc->symbol, "U8");
                return VELO_ERROR_LANG_RUNTIME;
            }
            cb->slots[i].p = ab->data + ab->offset;
            pending_array_len = (int64_t)ab->count;
            break;
        }
        case VELO_EXTERN_ARRAY_PTR: {
            /* DEC-CUDA-4 (a): an UNCOUNTED `Array[T]` -- the
             * U8_BUF arm above without the length, for any dtype. BORROWED:
             * the pointer is INTO the argument's own storage, which the
             * caller holds for the whole (inline, synchronous) call, so the
             * callee's writes land in it and nothing is freed --
             * `cb->bufs[i]` stays NULL, which the writeback loop keys on.
             * The same two refusals as U8_BUF, the same channel: a
             * dispatch (the job could outlive the buffer; the checker
             * refuses it first) and a strided view (a bare pointer promises
             * consecutive elements). `offset` is in ELEMENTS, so the base
             * scales by the dtype's width. */
            if (desc->runtime != VELO_LANG_EXTERN_RT_INLINE) {
                extern_callbuf_free(desc, cb);
                snprintf(errbuf, errcap,
                         "@extern: '%s': an Array argument cannot cross a "
                         "runtime= dispatch (the job outlives the caller's "
                         "buffer)",
                         desc->symbol);
                return VELO_ERROR_LANG_RUNTIME;
            }
            const struct velo_lang_array *ab = args[a].as.array;
            /* Unreachable by type (an Array argument is never None); the
             * native wrapper folds the same NULL into its strided fault. */
            if (ab == NULL) {
                extern_callbuf_free(desc, cb);
                snprintf(errbuf, errcap,
                         "@extern: '%s' was given no buffer for its 'Array' "
                         "argument",
                         desc->symbol);
                return VELO_ERROR_LANG_RUNTIME;
            }
            velo_tensor_ref_t r;
            r.data = ab->data;
            r.shape = ab->shape;
            r.strides = ab->strides;
            r.off = ab->offset;
            r.dtype = ab->dtype;
            r.ndim = ab->ndim;
            if (!velo_tensor_ref_is_flat_block(&r)) {
                extern_callbuf_free(desc, cb);
                const char *dn = velo_dtype_name((velo_dtype_t)ab->dtype);
                snprintf(errbuf, errcap, VELO_LANG_FAULT_EXTERN_STRIDED_BUF_FMT,
                         desc->symbol, dn != NULL ? dn : "?");
                return VELO_ERROR_LANG_RUNTIME;
            }
            cb->slots[i].p =
                ab->data +
                (size_t)ab->offset * velo_dtype_size((velo_dtype_t)ab->dtype);
            break;
        }
        case VELO_EXTERN_U8_ARRAY: {
            /* T-CAP c: build a fresh `uint8_t[]` buffer from the list's
             * VALUES — every byte is COPIED (never borrowed, unlike
             * STR_ARRAY's element bytes above), so the buffer is
             * self-contained. The paired VELO_EXTERN_ARRAY_LEN slot
             * (always immediately next) reads `pending_array_len`, set
             * here — the length crosses even when the list is empty (a
             * 1-byte allocation sidesteps a zero-size malloc's
             * ambiguity, matching the STR_ARRAY '+1' idiom above; only
             * `n` bytes of it are ever written or reported). Non-optional
             * by the checker, so no NULL-list arm, matching STR_ARRAY. */
            const struct velo_lang_list *xs = args[a].as.list;
            size_t n = velo_lang_list_len(xs);
            uint8_t *arr = (uint8_t *)malloc(n > 0 ? n : 1);
            if (arr == NULL) {
                extern_callbuf_free(desc, cb);
                snprintf(errbuf, errcap, "@extern: out of memory");
                return VELO_ERROR_OUT_OF_MEMORY;
            }
            for (size_t k = 0; k < n; k++) {
                arr[k] = (uint8_t)velo_lang_list_get_payload(xs, k).as.i;
            }
            cb->bufs[i] = arr;
            cb->slots[i].p = arr;
            pending_array_len = (int64_t)n;
            break;
        }
        case VELO_EXTERN_STR:
            /* Pass the velo string as a C string, its bytes or a copy in
             * the pool, which outlives a pointer the callee hands back into
             * it (strchr). Borrowing is safe ONLY for the SYNC path (the
             * caller is on this thread, inside the call). BOTH dispatched
             * kinds deep-copy this pointer afterwards (see
             * velo_lang_extern_dispatch): noreturn because the mainloop
             * borrows forever, complex because R1 lets the caller ABANDON the
             * wait at a Domain deadline and unwind the pools these bytes live
             * in while the tier thread still reads them. An embedded NUL
             * truncates the C view. The callee borrows the bytes read-only
             * (the cast is the ABI's, as for `char **`). */
            cb->slots[i].p =
                (void *)(args[a].as.str != NULL
                             ? velo_lang_string_cstr(strpool, args[a].as.str)
                             : "");
            if (cb->slots[i].p == NULL) {
                extern_callbuf_free(desc, cb);
                snprintf(errbuf, errcap, "@extern: out of memory");
                return VELO_ERROR_OUT_OF_MEMORY;
            }
            break;
        case VELO_EXTERN_STRUCT_PTR: {
            /* Pack the velo struct's fields into a fresh C-layout buffer
             * and pass its address; the callee may fill it (unpacked back
             * in extern_unmarshal). */
            const velo_extern_struct_layout_t *L = desc->param_layout[i];
            assert(L != NULL); /* a STRUCT_PTR param always carries its
                                  layout */
            /* SLACK past the modelled size: an `@extern` struct may model
             * only a C struct's documented PREFIX (struct tm's standard
             * nine members — glibc's tm_gmtoff/tm_zone trail them), and a
             * callee that WRITES the whole C struct (mktime normalizes
             * and fills tm_gmtoff/tm_zone) wrote past a modelled-size
             * buffer into the heap: a pre-existing overflow ASan cannot
             * see (libc is uninstrumented), found only when an
             * unrelated allocation moved what it corrupted. The native
             * backend passes the real C type and needs none of this. */
            void *buf = calloc(1, L->size + VELO_EXTERN_STRUCT_SLACK);
            if (buf == NULL) {
                extern_callbuf_free(desc, cb);
                snprintf(errbuf, errcap, "@extern: out of memory");
                return VELO_ERROR_OUT_OF_MEMORY;
            }
            const struct velo_lang_struct *s = args[a].as.strct;
            for (int j = 0; j < L->nfields && s != NULL; j++) {
                velo_lang_extern_pack_scalar(
                    (char *)buf + L->field_offsets[j],
                    (velo_extern_ctype_t)L->field_kinds[j],
                    velo_lang_struct_get(s, (size_t)j));
            }
            cb->bufs[i] = buf;
            cb->slots[i].p = buf;
        } break;
        case VELO_EXTERN_EMIT_FN: {
            /* One velo argument — the (Chan[T], T) pair — fans out to the
             * TWO C slots this and the ENV entry below describe: the
             * fixed-signature runtime stub, and a run-owned envelope.
             * The belt behind the checker's dispatch refusal: a NULL ctx
             * means a path with no run to own the envelope. */
            if (emit == NULL) {
                extern_callbuf_free(desc, cb);
                snprintf(errbuf, errcap,
                         "@extern: an Emit callback cannot cross a runtime= "
                         "dispatch");
                return VELO_ERROR_LANG_RUNTIME;
            }
            velo_error_code_t he = emit_ensure_host(emit, errbuf, errcap);
            if (he != VELO_SUCCESS) {
                extern_callbuf_free(desc, cb);
                return he;
            }
            const struct velo_lang_list *pr = args[a].as.list;
            if (pr == NULL || velo_lang_list_len(pr) != 2) {
                extern_callbuf_free(desc, cb);
                snprintf(errbuf, errcap,
                         "@extern: an Emit argument is a (Chan[T], T) pair");
                return VELO_ERROR_LANG_RUNTIME;
            }
            /* The pair is a heterogeneous tuple literal: MAKE_TUPLE stamped
             * its positions (CHAN, T), so each read below
             * is by its own position's kind. */
            velo_chan_host_emit_t *env =
                emit_env_new(emit, velo_lang_list_get(pr, 0).as.chan,
                             velo_lang_list_get(pr, 1).as.i);
            if (env == NULL) {
                extern_callbuf_free(desc, cb);
                snprintf(errbuf, errcap, "@extern: out of memory");
                return VELO_ERROR_OUT_OF_MEMORY;
            }
            /* A function pointer is not a void * in ISO C — copy the
             * representation (identical on every supported ABI, and the
             * reverse of the dlsym cast the loader already leans on). */
            int (*fp)(void *) = velo_chan_host_emit_stub;
            memcpy((void *)&cb->slots[i].p, (const void *)&fp,
                   sizeof cb->slots[i].p);
            cb->emit_env = env; /* consumed by the ENV entry next */
        } break;
        /* Every scalar row: the row's own narrowing into the slot (the
         * union's members all start at offset 0, so packing at the slot's
         * address IS the typed member store). */
#define EXTERN_ARG_ROW(ID, NAME, C, FFI, SIZE, VK, FIXED, POS)                 \
    case VELO_EXTERN_##ID:
            VELO_EXTERN_SCALAR_ROWS(EXTERN_ARG_ROW)
#undef EXTERN_ARG_ROW
            velo_lang_extern_pack_scalar(&cb->slots[i], kind, args[a]);
            break;
        case VELO_EXTERN_VOID:
        case VELO_EXTERN_STRUCT_VAL:
        case VELO_EXTERN_ARRAY_LEN:
        case VELO_EXTERN_EMIT_ENV:
            /* Never an argument here: VOID / STRUCT_VAL are return-only
             * (checker), ARRAY_LEN and EMIT_ENV took the `continue` arms
             * above. The int64 store the former `default:` made. */
            cb->slots[i].i64 = vi;
            break;
        }
        cb->argp[i] = &cb->slots[i];
    }

    cb->ret.a = 0;
    cb->rvalue = &cb->ret;
    /* A struct-by-value return writes into its OWN C-layout buffer (the
     * scalar ret union is too small); libffi fills it per
     * FFI_TYPE_STRUCT. Sized at least TWO ffi_arg registers: a small
     * struct returned in registers has libffi write a full two-register
     * span, so a buffer of only the struct's byte size would be overrun.
     * calloc gives max alignment. */
    if (desc->ret_kind == VELO_EXTERN_STRUCT_VAL) {
        size_t rsz = desc->ret_layout->size;
        if (rsz < 2 * sizeof(ffi_arg)) {
            rsz = 2 * sizeof(ffi_arg);
        }
        cb->ret_struct_buf = calloc(1, rsz);
        if (cb->ret_struct_buf == NULL) {
            extern_callbuf_free(desc, cb);
            snprintf(errbuf, errcap, "@extern: out of memory");
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        cb->rvalue = cb->ret_struct_buf;
    }
    return VELO_SUCCESS;
}

/* The ONLY piece a dispatched job's tier thread runs: pure C, no velo
 * pools, no AST — everything it reads or writes lives in the job's own
 * callbuf (published to the caller by the promise fulfil that follows). */
static void
extern_raw_call(velo_lang_extern_desc_t *desc, extern_callbuf_t *cb)
{
    extern_cache_t *c =
        atomic_load_explicit(&desc->cache, memory_order_acquire);
    ffi_call(&c->cif, c->fn, cb->rvalue, cb->argp);
}

/* @p struct_arg_writeback: does a STRUCT-PTR argument's C-mutated fields get
 * written back into the caller's own velo struct? The SYNC caller
 * (velo_lang_extern_call) passes true — the caller is still the one thread
 * touching both the struct and the call, exactly as native's sync wrapper
 * does. The DISPATCHED-complex caller (velo_lang_extern_dispatch_result)
 * passes false (scheduler-scale Slice A, DEC-CX-3): admitting a native
 * struct ARG to the C backend's runtime="complex" dispatch made that shape
 * INPUT-ONLY on native (the tier thread that runs the raw call frees its own
 * packed copy right after fulfilling — extern_pool.c's
 * velo_extern_pool_dispatch_complex — long before an awaiting caller could
 * read a mutation back out of it), so the VM must match or a C function that
 * mutates its struct argument silently disagrees between backends (measured:
 * native reads the field UNCHANGED after the call, VM read it MUTATED).
 * Never touches a NORETURN dispatch either way — that path never reaches
 * extern_unmarshal at all (no caller ever resumes to unmarshal into).
 *
 * Keyed on the CALL PATH, deliberately, not on what the C backend happens to
 * admit today: EVERY runtime="complex" declaration is input-only on the VM
 * now, including a shape the C backend still declines (a str return with a
 * struct arg, say) — docs/lang/README.md states the rule as "input-only on
 * BOTH backends" with no carve-out for "only where native lowers". One
 * language-wide rule is simpler to keep coherent than a rule that tracks the
 * gate's admitted set and would need re-deriving every time that set grows
 * (Slice B/C). Do not narrow this back to "only structs native can lower". */
/* A scalar RETURN by value kind. An integer smaller than ffi_arg comes back
 * PROMOTED to ffi_arg (sign/zero-extended per the row's libffi type), so the
 * int64 view is the value (a u64 above 2^63 wraps negative); a float /
 * double is written as itself at the buffer's start; any nonzero C boolean
 * is true (gboolean documents nonzero, not 1). */
#define EXTERN_RET_INT(cb, ct) velo_lang_int((cb)->ret.i)
#define EXTERN_RET_FLOAT(cb, ct)                                               \
    velo_lang_extern_unpack_scalar(&(cb)->ret, (ct))
#define EXTERN_RET_BOOL(cb, ct) velo_lang_bool((cb)->ret.i != 0)

static velo_error_code_t
extern_unmarshal(velo_lang_extern_desc_t *desc, extern_callbuf_t *cb,
                 const velo_lang_value_t *args, velo_lang_value_t *out,
                 struct velo_lang_string_pool *strpool,
                 struct velo_lang_struct_pool *structpool,
                 struct velo_lang_list_pool *listpool,
                 bool struct_arg_writeback, char *errbuf, size_t errcap)
{
    switch ((velo_extern_ctype_t)desc->ret_kind) {
    case VELO_EXTERN_HANDLE:
        *out = velo_lang_extern_value(cb->ret.p);
        break;
    case VELO_EXTERN_STRUCT_VAL: {
        /* Unpack the returned C-layout buffer into a fresh velo struct
         * (its fields widened per the boundary kinds), tagged with the
         * struct's AST decl so it behaves like any velo struct value. */
        const velo_extern_struct_layout_t *L = desc->ret_layout;
        /* Stamped with the decl's VM layout; the C layout L
         * is the marshalling boundary's, read per field below. */
        struct velo_lang_struct *s =
            velo_lang_struct_new(structpool, desc->ret_slayout);
        if (s == NULL) {
            extern_callbuf_free(desc, cb);
            snprintf(errbuf, errcap, "@extern: out of memory");
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        for (int j = 0; j < L->nfields; j++) {
            velo_lang_struct_set(
                s, (size_t)j,
                velo_lang_extern_unpack_scalar(
                    (const char *)cb->ret_struct_buf + L->field_offsets[j],
                    (velo_extern_ctype_t)L->field_kinds[j]));
        }
        *out = velo_lang_struct_value(s);
    } break;
    case VELO_EXTERN_STR: {
        /* Copy the returned C string into a pooled velo string. Who
         * frees the C pointer is the binding's declaration: free= names
         * the releaser for a TRANSFER-FULL result and it is called
         * right after the copy (T-CAP a — without it PQescapeLiteral
         * and GI's owned strings leaked per call); absent, the result
         * is borrowed and velo never frees it. NULL becomes "" (and is
         * never passed to the releaser). */
        void *raw = cb->ret.p; /* keep the unqualified pointer: the
                                  releaser takes void *, and a const
                                  view here would manufacture a cast */
        const char *cs = raw;
        struct velo_lang_string *s =
            velo_lang_string_new(strpool, cs, cs != NULL ? strlen(cs) : 0);
        if (s == NULL) {
            extern_callbuf_free(desc, cb);
            snprintf(errbuf, errcap, "@extern: out of memory");
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        extern_cache_t *cc =
            atomic_load_explicit(&desc->cache, memory_order_acquire);
        if (raw != NULL && cc != NULL) {
            if (cc->free_fn != NULL) {
                cc->free_fn(raw);
            }
        }
        *out = velo_lang_string_value(s);
    } break;
    case VELO_EXTERN_VOID:
        *out = velo_lang_none();
        break;
        /* Every scalar row, by value kind (EXTERN_RET_<VK> above). */
#define EXTERN_RET_ROW(ID, NAME, C, FFI, SIZE, VK, FIXED, POS)                 \
    case VELO_EXTERN_##ID:                                                     \
        *out = EXTERN_RET_##VK(cb, VELO_EXTERN_##ID);                          \
        break;
        /* One arm per row; rows of one value kind answer alike. */
        // NOLINTNEXTLINE(bugprone-branch-clone)
        VELO_EXTERN_SCALAR_ROWS(EXTERN_RET_ROW)
#undef EXTERN_RET_ROW
    case VELO_EXTERN_STRUCT_PTR:
    case VELO_EXTERN_STR_ARRAY:
    case VELO_EXTERN_U8_ARRAY:
    case VELO_EXTERN_U8_BUF:
    case VELO_EXTERN_ARRAY_LEN:
    case VELO_EXTERN_EMIT_FN:
    case VELO_EXTERN_EMIT_ENV:
    case VELO_EXTERN_ARRAY_PTR:
        /* Argument-only shapes, never a return (checker): the int read the
         * former `default:` made. */
        *out = velo_lang_int(cb->ret.i);
        break;
    }
    free(cb->ret_struct_buf); /* NULL unless a struct-by-value return */
    cb->ret_struct_buf = NULL;

    /* `Out[T]`: the C result and each out come back TOGETHER, in
     * declaration order, exactly as the checker rewrote the signature — a
     * tuple, which the VM represents as a list. A `None` C return
     * contributes nothing, so a void callee with ONE out yields it BARE;
     * the checker made the same choice from the same rule. */
    if (desc->nouts > 0) {
        bool c_value = desc->ret_kind != VELO_EXTERN_VOID;
        velo_lang_value_t vals[VELO_EXTERN_MAX_PARAMS + 1];
        int nv = 0;
        if (c_value) {
            vals[nv++] = *out;
        }
        for (int i = 0; i < desc->nparams; i++) {
            if ((desc->out_mask & (1u << (unsigned)i)) == 0) {
                continue;
            }
            uint8_t k = desc->out_kinds[i];
            if (k == VELO_EXTERN_HANDLE) {
                vals[nv++] = velo_lang_extern_value(cb->outbuf[i].p);
            } else {
                /* The SAME widening a native `@extern` struct's field gets
                 * on the way out — one helper, so an out and a field can
                 * never disagree about what an i16 becomes. */
                vals[nv++] = velo_lang_extern_unpack_scalar(
                    &cb->outbuf[i], (velo_extern_ctype_t)k);
            }
        }
        if (nv == 1) {
            *out = vals[0];
        } else {
            /* A heterogeneous tuple: each position stored by the kind the
             * descriptor recorded for it at compile time (DEC-412-S3-4 (b);
             * the tuple borrows the array). */
            struct velo_lang_list *tup = velo_lang_tuple_new(
                listpool, (size_t)nv, desc->ret_tuple_kinds);
            if (tup == NULL) {
                extern_callbuf_free(desc, cb);
                snprintf(errbuf, errcap, "@extern: out of memory");
                return VELO_ERROR_OUT_OF_MEMORY;
            }
            for (int i = 0; i < nv; i++) {
                /* Every position is BARE (an extern produces no cell: a
                 * handle is its HANDLE slot). */
                velo_lang_list_set(tup, (size_t)i, vals[i]);
            }
            *out = velo_lang_list_value(tup);
        }
    }

    /* Unpack each struct-ptr buffer back into its velo struct (so the
     * callee's writes are visible), then free the buffers. The velo
     * argument is the plan's (desc->velo_args): an out,
     * an EMIT_ENV or an ARRAY_LEN consumes none. (The former second cursor
     * advanced for EMIT_ENV / ARRAY_LEN once and shifted every later
     * write-back by one, reading `args[]` past `argc` -- a review Blocker
     * that index-by-plan makes inexpressible.) */
    for (int i = 0; i < desc->nparams; i++) {
        if (desc->velo_args[i] == VELO_EXTERN_NO_VELO_ARG) {
            continue;
        }
        int mine = (int)desc->velo_args[i];
        if (cb->bufs[i] == NULL) {
            continue;
        }
        /* bufs[i] now carries TWO owners' shapes (T-CAP b): a
         * struct-ptr param's pack buffer (write the callee's mutations
         * back through its layout) or a List[str]'s char*[] (nothing to
         * write back — the crash class this guard closes: the layout is
         * NULL for an array, and treating every non-NULL buf as a pack
         * dereferenced it). Both are freed here either way. */
        if (desc->param_kinds[i] == VELO_EXTERN_STRUCT_PTR &&
            struct_arg_writeback) {
            /* Keyed on the KIND, the same axis the marshal writes
             * (review nit: layout-nullness answered right but on the
             * wrong axis — the assert keeps the pairing meaningful).
             * Gated on struct_arg_writeback (scheduler-scale Slice A,
             * DEC-CX-3) — see this function's own doc: the DISPATCHED
             * complex caller passes false, so its native twin's
             * input-only struct-arg semantics are not silently
             * out-VM'd here. */
            const velo_extern_struct_layout_t *L = desc->param_layout[i];
            assert(L != NULL);
            struct velo_lang_struct *s = args[mine].as.strct;
            for (int j = 0; j < L->nfields && s != NULL; j++) {
                velo_lang_struct_set(
                    s, (size_t)j,
                    velo_lang_extern_unpack_scalar(
                        (char *)cb->bufs[i] + L->field_offsets[j],
                        (velo_extern_ctype_t)L->field_kinds[j]));
            }
        }
        free(cb->bufs[i]);
        cb->bufs[i] = NULL;
    }
    return VELO_SUCCESS;
}

#undef EXTERN_RET_BOOL
#undef EXTERN_RET_FLOAT
#undef EXTERN_RET_INT

velo_error_code_t
velo_lang_extern_call(velo_lang_extern_desc_t *desc,
                      const velo_lang_value_t *args, int argc,
                      velo_lang_value_t *out,
                      struct velo_lang_string_pool *strpool,
                      struct velo_lang_struct_pool *structpool,
                      struct velo_lang_list_pool *listpool,
                      velo_lang_emit_ctx_t *emit, char *errbuf, size_t errcap)
{
    velo_error_code_t e = extern_ensure_prepared(desc, errbuf, errcap);
    if (e != VELO_SUCCESS) {
        return e;
    }
    extern_callbuf_t cb;
    e = extern_marshal(desc, args, argc, &cb, emit, strpool, errbuf, errcap);
    if (e != VELO_SUCCESS) {
        return e;
    }
    extern_raw_call(desc, &cb);
    /* The SYNC path keeps its struct-arg writeback unchanged — true. */
    return extern_unmarshal(desc, &cb, args, out, strpool, structpool, listpool,
                            /*struct_arg_writeback=*/true, errbuf, errcap);
}

/* --- the DISPATCHED runtime= path (S6b) ------------------------------------
 *
 * A runtime="complex" call is posted to an acquired dedicated scheduler
 * as an extern_job_t task; the CALLER parks on the job's future (the S6a
 * keep-alive contract term 1 — the dispatching slice's VM returns
 * through velo_future_await before anything else runs). The job's tier
 * thread runs ONLY the first-call prepare (complex) and the raw call, then
 * releases the scheduler, fulfils, and ends the in-flight count — in that
 * order, so a next dispatch can acquire the scheduler the moment the
 * caller can observe the result.
 * A runtime="noreturn" call is fire-and-forget: no future, no park, the
 * scheduler is marked never-returning (the tier's teardown skips joining
 * its thread — the process is exiting), and str arguments are
 * DEEP-COPIED because the caller's pools move on while the mainloop
 * borrows them forever. */

typedef struct extern_job {
    velo_task_header_t header;
    velo_lang_extern_desc_t *desc;
    extern_callbuf_t cb;
    velo_future_t *f; /* completion future — the job holds its OWN
                         reference (either side may die first); NULL for
                         noreturn */
    uint32_t pool_id;
    /* The deep-copied str args, BOTH runtime kinds (R1: a complex
     * caller may abandon at a deadline and unwind its pools, so the job
     * must never borrow them). complex frees the copies right after the
     * raw call; noreturn keeps them forever — the mainloop borrows them
     * for the process's lifetime, by design. */
    char *owned_strs[VELO_EXTERN_MAX_PARAMS];
    /* complex: the tier thread's extern_ensure_prepared verdict, and its
     * reason, read by the caller only after the future reads ready. */
    velo_error_code_t prep_rc;
    char prep_err[VELO_LANG_EVAL_ERROR_MAX];
} extern_job_t;

static velo_task_status_t
extern_job_run(velo_task_header_t *self)
{
    VELO_TASK_INFO_ANON();
    VELO_TASK_ENTRY_1(self, READY);

READY: {
    extern_job_t *j = VELO_CONTAINER_OF(self, extern_job_t, header);
    if (j->f == NULL) {
        /* NORETURN (no future, fire-and-forget): leave the QSBR participant
         * set before a call that never comes back. qsbr_safe_epoch takes the
         * MINIMUM local epoch over every ONLINE participant, so a thread that
         * stops reporting quiescent pins it forever and nothing in the process
         * can reclaim again -- and tier_teardown skips velo_scheduler_destroy
         * for a noreturn id, so it never goes offline there either.
         *
         * The stall predates task-header retirement; retirement widened it
         * from the opt-in ptrie GC to every task's header, ring and storage.
         * Same move engine.c makes around its blocking waits. The COMPLEX arm
         * must NOT do this: it returns, keeps reporting, and its caller is
         * parked on j->f. Twin of the fix in extern_pool.c's
         * extern_nrt_job_run. */
        velo_qsbr_offline((unsigned)VELO_TASK_SCHED_ID(self->task_id));
    }
    /* complex: the first call's library load and symbol lookup run HERE,
     * not on the caller's scheduler: a load is blocking I/O, and the
     * caller's slice must stay inside its budget. A failure skips the call and
     * reaches the caller through prep_rc after the fulfil. noreturn prepared on
     * the caller (nobody awaits its outcome). */
    if (j->f != NULL) {
        j->prep_rc =
            extern_ensure_prepared(j->desc, j->prep_err, sizeof(j->prep_err));
    }
    /* BLOCKS this dedicated thread for the call's whole duration — that
     * is the tier's purpose. (The cooperative watchdog will log a
     * slice-budget overrun per job; expected for a declared-long call.) */
    if (j->prep_rc == VELO_SUCCESS) {
        extern_raw_call(j->desc, &j->cb);
    }
    if (j->f != NULL) {
        /* The deep-copied str INPUTS are done with (the result crosses in
         * cb.ret and the Out slots, which the copy loop skips) — freed
         * BEFORE the fulfil so "the tier thread is done with the
         * buffers" stays true at the caller's acquire. noreturn keeps
         * its copies forever, by design. */
        for (int i = 0; i < j->desc->nparams; i++) {
            free(j->owned_strs[i]);
            j->owned_strs[i] = NULL;
        }
        velo_extern_pool_release(j->pool_id);
        uint8_t ok = 1;
        (void)velo_promise_fulfill(j->f, &ok, sizeof(ok));
        velo_future_release(j->f); /* the job's own reference */
        j->f = NULL;
        velo_extern_job_end();
    } else {
        /* A runtime="noreturn" symbol RETURNED: it was mislabeled. The
         * scheduler stays claimed (by declaration it was forever). */
        VELO_WARNING("@extern '%s' is runtime=\"noreturn\" but returned",
                     j->desc->symbol);
    }
    VELO_TASK_SUCCEED(self);
}

terminate:
    /* UNREACHABLE TODAY, and deliberately not wired (review-weighed): a
     * job is never velo_task_register'd, belongs to no Domain/nursery,
     * and the ready-band teardown drain uses velo_task_destroy, not the
     * terminate path — so no signal can route here. If a future slice
     * makes jobs signalable, this label inherits the FULL cleanup
     * obligation: velo_extern_pool_release, velo_promise_break + the
     * job's future reference, velo_extern_job_end (an unmatched begin is
     * an eternal 2 kHz poll — extern_pool.h contract term 2), and
     * extern_callbuf_free. */
    return VELO_TASK_STATUS_SUCCESS;
}

velo_error_code_t
velo_lang_extern_dispatch(velo_lang_extern_desc_t *desc,
                          const velo_lang_value_t *args, int argc,
                          struct velo_lang_string_pool *strpool,
                          struct velo_future **out_future, void **out_job,
                          char *errbuf, size_t errcap)
{
    bool noreturn = desc->runtime == VELO_LANG_EXTERN_RT_NORETURN;
    if (noreturn) {
        velo_error_code_t pe = extern_ensure_prepared(desc, errbuf, errcap);
        if (pe != VELO_SUCCESS) {
            return pe;
        }
    }
    extern_job_t *j = calloc(1, sizeof(*j));
    if (j == NULL) {
        snprintf(errbuf, errcap, "@extern: out of memory");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_error_code_t e =
        extern_marshal(desc, args, argc, &j->cb, NULL, strpool, errbuf, errcap);
    if (e != VELO_SUCCESS) {
        free(j);
        return e;
    }
    j->desc = desc;
    {
        /* Deep-copy str arguments for BOTH runtime kinds, BEFORE the pool
         * acquire (a failed copy must not strand a scheduler already
         * marked never-returning). noreturn: the mainloop borrows them
         * for the process's lifetime. complex (R1): the caller may
         * ABANDON the wait at a Domain deadline and unwind — a borrowed
         * pointer into its pools would then be a tier-thread UAF; the
         * copies are freed by the job right after the raw call. */
        for (int i = 0; i < desc->nparams; i++) {
            if ((desc->out_mask & (1u << (unsigned)i)) != 0 ||
                desc->param_kinds[i] != VELO_EXTERN_STR) {
                continue;
            }
            const char *src = (const char *)j->cb.slots[i].p;
            size_t n = strlen(src);
            char *cp = malloc(n + 1);
            if (cp == NULL) {
                for (int k = 0; k < i; k++) {
                    free(j->owned_strs[k]);
                }
                extern_callbuf_free(desc, &j->cb);
                free(j);
                snprintf(errbuf, errcap, "@extern: out of memory");
                return VELO_ERROR_OUT_OF_MEMORY;
            }
            memcpy(cp, src, n + 1);
            j->owned_strs[i] = cp;
            j->cb.slots[i].p = cp;
        }
    }
    int id = velo_extern_pool_acquire();
    if (id < 0) {
        for (int k = 0; k < desc->nparams; k++) {
            free(j->owned_strs[k]);
        }
        extern_callbuf_free(desc, &j->cb);
        free(j);
        snprintf(errbuf, errcap, VELO_LANG_FAULT_EXTERN_NO_SCHEDULER_FMT,
                 noreturn ? "noreturn" : "complex", desc->symbol);
        return VELO_ERROR_LANG_RUNTIME;
    }
    j->pool_id = (uint32_t)id;
    velo_scheduler_t *target = g_velo_schedulers[id];
    if (target == NULL) {
        velo_extern_pool_release((uint32_t)id);
        for (int k = 0; k < desc->nparams; k++) {
            free(j->owned_strs[k]);
        }
        extern_callbuf_free(desc, &j->cb);
        free(j);
        snprintf(errbuf, errcap,
                 "@extern: dedicated scheduler %d has no registry entry", id);
        return VELO_ERROR_LANG_RUNTIME;
    }
    /* THE CALLER'S HANDLE, held in a LOCAL that is never re-read from `j`.
     * `j` belongs to the tier thread from the post onwards, so `j->f` is
     * readable only before it — an invariant this function broke once (the
     * comment on the publish below) and that `velo_lang_extern_dispatch_result`
     * already answers by taking the future as a PARAMETER. A local cannot be
     * raced, so the ordering below stops being load-bearing. */
    velo_future_t *fut = NULL;
    if (!noreturn) {
        fut = velo_future_create();
        if (fut == NULL) {
            velo_extern_pool_release((uint32_t)id);
            for (int k = 0; k < desc->nparams; k++) {
                free(j->owned_strs[k]);
            }
            extern_callbuf_free(desc, &j->cb);
            free(j);
            snprintf(errbuf, errcap, "@extern: out of memory");
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        j->f = fut;
        /* The job's OWN reference (rc 2 total): a cancelled caller
         * releases its reference without ever consuming, and the fulfil
         * must not touch a freed cell. */
        velo_ref_inc(&fut->rc);
        /* Counted BEFORE the post (the S6a contract): the caller's engine
         * must already refuse to idle-exit on its first pass after this
         * returns. */
        velo_extern_job_begin();
    } else {
        velo_extern_pool_mark_noreturn((uint32_t)id);
    }
    velo_task_header_init(&j->header, VELO_EXTERN_JOB_TASK_TYPE,
                          extern_job_run);
    j->header.sched_state = VELO_TASK_STATUS_READY;
    /* PUBLISH BEFORE THE POST. `velo_scheduler_queue_task` hands `j` to a
     * DEDICATED TIER THREAD that may run `extern_job_run` to completion before
     * this function executes another instruction, and that job's last acts are
     * `velo_future_release(j->f); j->f = NULL;`. Reading `j->f` after the post
     * was therefore a DATA RACE on a non-atomic pointer — the post's unlock
     * orders this thread TO the tier and nothing orders the tier's store back —
     * and the loser read NULL. (Stated from the happens-before edges, not from
     * a TSan run: this project's tsan_build gate is compile-only.)
     *
     * Two consequences, and the second is why no sanitizer tier ever caught
     * it. The caller publishes a NULL future, so `vm.c`'s EXTERN_CALL returns
     * VM_OUTCOME_EXTERN_WAIT with a NULL `extern_future`, `velo_future_await`
     * refuses it, and the program dies with "the task could not park on a
     * dispatched extern" — a diagnostic that blames a registry/timer OOM for
     * what is really this read. AND the caller's future reference is never
     * released, so a losing run leaks the job and the future cell (LSan: 928
     * bytes in 2 allocations = 760 + 168, measured) — a leak the ASan tiers
     * would have reported at the race's own rate, which is to say almost never.
     *
     * MEASURED (2026-08-23) on `tests/system/scripts/extern_complex_bool.velo`
     * under `--extern-schedulers 1`: 3 failures in 179 runs with the read after
     * the post, 0 in 600 with it before. The DETERMINISTIC form is the one to
     * re-run: revert this publish below the post and sleep 50 ms between them —
     * 3/3 fail; the same sleep with the publish above — 3/3 pass, so this
     * closes the window rather than narrowing it.
     *
     * THE NO-LOAD CONTROL IS THE FINDING, and it retired a theory this repo
     * carried for days: those runs were on an IDLE box, and under a 3-core load
     * the SAME build failed only once in 300. This was logged as the
     * "complex-tier CONTENTION flake" (three rows, four firings, three ladder
     * retries on 2026-08-22 alone) and the queued fix was to serialize the
     * rt-parity block in ctest — which would have bought nothing. Contention
     * makes it RARER, because a busy tier thread is slower to reach the NULL
     * store. When a flake's theory is "load", run the no-load control first.
     *
     * The ordering is not load-bearing — `fut` above is a local, so a
     * future re-hoist below the post still reads the caller's own copy — but
     * the publish stays here as the plain statement of the invariant.
     *
     * The native backend never had the bug: its twin
     * `velo_extern_pool_dispatch_complex` takes the future as an INPUT
     * parameter, so there is nothing to read back. That asymmetry is why the
     * row surfaced as a parity DIVERGE with only the VM side failing. */
    if (!noreturn) {
        *out_future = fut;
        *out_job = j;
    }
    velo_scheduler_queue_task(target, &j->header);
    if (noreturn) {
        /* Fire-and-forget: drop the creation reference — the queue's is
         * the only live one, so a mislabeled symbol that RETURNS frees
         * the job on its SUCCESS. */
        velo_task_release(&j->header);
        *out_future = NULL;
        if (out_job != NULL) {
            *out_job = NULL;
        }
        return VELO_SUCCESS;
    }
    return VELO_SUCCESS;
}

velo_error_code_t
velo_lang_extern_dispatch_result(velo_lang_extern_desc_t *desc, void *jobp,
                                 struct velo_future *f,
                                 const velo_lang_value_t *args,
                                 velo_lang_value_t *out,
                                 struct velo_lang_string_pool *strpool,
                                 struct velo_lang_struct_pool *structpool,
                                 struct velo_lang_list_pool *listpool,
                                 char *errbuf, size_t errcap)
{
    extern_job_t *j = jobp;
    /* The caller observed the future READY (an acquire) before calling
     * here, so the job's callbuf writes — published by the fulfil's
     * release — are visible; the tier thread is done with the buffers.
     * The future arrives as a PARAMETER, never via j->f: the tier thread
     * nulls j->f right after its fulfil, so a read here RACED it —
     * review-measured losing on every dispatch, leaking the cell. */
    /* The DISPATCHED complex path suppresses struct-arg writeback — false
     * (scheduler-scale Slice A, DEC-CX-3): native's complex dispatch never
     * writes a struct arg back (its tier thread frees the packed copy right
     * after fulfilling), so this VM path must not either, or the two
     * backends silently disagree on a C function that mutates its struct
     * argument. See extern_unmarshal's own doc. */
    velo_error_code_t e = j->prep_rc;
    if (e != VELO_SUCCESS) {
        /* The tier thread could not prepare the call, so it never ran. */
        extern_callbuf_free(desc, &j->cb);
        snprintf(errbuf, errcap, "%s", j->prep_err);
    } else {
        e = extern_unmarshal(desc, &j->cb, args, out, strpool, structpool,
                             listpool, /*struct_arg_writeback=*/false, errbuf,
                             errcap);
    }
    velo_future_release(f); /* the caller's reference */
    /* The creation reference; the queue's was dropped at the job's
     * SUCCESS, so whichever of the two drops last frees. */
    velo_task_release(&j->header);
    return e;
}

void
velo_lang_extern_dispatch_abandon(void *jobp, struct velo_future *f)
{
    /* The deadline walk-away (contract in extern_ffi.h): drop exactly the
     * two references dispatch_result would have dropped, and consume
     * NOTHING — the tier thread still owns the callbuf and the future's
     * fulfil side. */
    extern_job_t *j = jobp;
    velo_future_release(f);
    velo_task_release(&j->header);
}

void
velo_lang_extern_desc_free(velo_lang_extern_desc_t *desc)
{
    if (desc == NULL) {
        return;
    }
    free(desc->symbol);
    desc->symbol = NULL;
    free(desc->lib);
    desc->lib = NULL;
    free(desc->free_symbol);
    desc->free_symbol = NULL;
    /* EVERY slot, not just the first nparams: the builder sets nparams only
     * after its parameter loop, so a mid-loop failure leaves earlier layouts
     * past it (the descriptors are calloc'd, so an unused slot is NULL). */
    for (int i = 0; i < VELO_EXTERN_MAX_PARAMS; i++) {
        free(desc->param_layout[i]);
        desc->param_layout[i] = NULL;
    }
    free(desc->ret_layout); /* a struct-by-value return's layout (owned) */
    desc->ret_layout = NULL;
    /* Teardown runs after the run has joined every core (a relaxed
     * exchange is enough; nobody can first-call any more). */
    extern_cache_t *c =
        atomic_exchange_explicit(&desc->cache, NULL, memory_order_relaxed);
    if (c != NULL) {
        velo_dynlib_close(c->lib_handle);
        free(c);
    }
}

#else /* !VELO_LANG_HAVE_FFI — libffi not built in */

size_t
velo_lang_extern_ctype_ffi_size(velo_extern_ctype_t ct)
{
    (void)ct;
    return 0; /* no libffi: the VM binds nothing */
}

velo_error_code_t
velo_lang_extern_call(velo_lang_extern_desc_t *desc,
                      const velo_lang_value_t *args, int argc,
                      velo_lang_value_t *out,
                      struct velo_lang_string_pool *strpool,
                      struct velo_lang_struct_pool *structpool,
                      struct velo_lang_list_pool *listpool,
                      velo_lang_emit_ctx_t *emit, char *errbuf, size_t errcap)
{
    (void)desc;
    (void)args;
    (void)argc;
    (void)listpool;
    (void)out;
    (void)strpool;
    (void)structpool;
    (void)emit;
    snprintf(errbuf, errcap,
             "@extern is not executable: this build has no libffi");
    return VELO_ERROR_LANG_UNSUPPORTED;
}

velo_error_code_t
velo_lang_extern_dispatch(velo_lang_extern_desc_t *desc,
                          const velo_lang_value_t *args, int argc,
                          struct velo_lang_string_pool *strpool,
                          struct velo_future **out_future, void **out_job,
                          char *errbuf, size_t errcap)
{
    (void)args;
    (void)argc;
    (void)strpool;
    (void)out_future;
    (void)out_job;
    snprintf(errbuf, errcap,
             "@extern: '%s' cannot be dispatched (this velo was built "
             "without libffi)",
             desc != NULL ? desc->symbol : "?");
    return VELO_ERROR_LANG_RUNTIME;
}

velo_error_code_t
velo_lang_extern_dispatch_result(velo_lang_extern_desc_t *desc, void *jobp,
                                 struct velo_future *f,
                                 const velo_lang_value_t *args,
                                 velo_lang_value_t *out,
                                 struct velo_lang_string_pool *strpool,
                                 struct velo_lang_struct_pool *structpool,
                                 struct velo_lang_list_pool *listpool,
                                 char *errbuf, size_t errcap)
{
    (void)desc;
    (void)jobp;
    (void)f;
    (void)args;
    (void)out;
    (void)strpool;
    (void)structpool;
    (void)listpool;
    snprintf(errbuf, errcap, "@extern: built without libffi");
    return VELO_ERROR_LANG_RUNTIME;
}

void
velo_lang_extern_dispatch_abandon(void *jobp, struct velo_future *f)
{
    /* Unreachable without libffi (nothing dispatches), kept for the
     * link. */
    (void)jobp;
    (void)f;
}

void
velo_lang_extern_desc_free(velo_lang_extern_desc_t *desc)
{
    if (desc == NULL) {
        return;
    }
    free(desc->symbol);
    desc->symbol = NULL;
    free(desc->lib);
    desc->lib = NULL;
    free(desc->free_symbol);
    desc->free_symbol = NULL;
    /* No cache is ever built without libffi. */
}

#endif /* VELO_LANG_HAVE_FFI */
