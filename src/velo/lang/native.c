/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native.c
 * @brief domain.velo native builtin registry (see native.h).
 *
 * The conversions str()/int()/float() and len() are ordinary rows here, so both
 * backends and the checker share one definition of every builtin.
 *
 * libm is NOT here. sqrt/sin/cos/tan/exp/log/pow and floor/ceil are the `math`
 * standard-library module (src/velo/lang/stdlib/math.velo), reaching C through
 * @extern. What remains of arithmetic is what a C signature cannot express:
 * abs/min/max are variadic and/or int-or-float (returning their argument's own
 * numeric kind), and round is half-to-even rather than a libm rename.
 *
 * Split by concern: native_io.c (files, sockets, stdin, line builders) and
 * native_debug.c (the `debug` module's rows); the registry table g_natives and
 * the lookups stay here, and what the files call across is declared in
 * native_internal.h.
 */

#include <assert.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h> /* uintptr_t (id) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/chan.h"      /* velo_chan_len (len) */
#include "velo/chan_host.h" /* emit.dropped(): the stub-drop aggregate */
#include "velo/lang/array.h"
#include "velo/lang/bitlang.h"
#include "velo/lang/bytecode.h"   /* VELO_NATIVE_INDEX_LIMIT (the row cap) */
#include "velo/lang/cgkeyed.h"    /* velo_cglist_sum_* (sum) */
#include "velo/lang/cgstr.h"      /* the string span core both backends call */
#include "velo/lang/dict.h"       /* velo_lang_dict->count (len) */
#include "velo/lang/faultmsg.h"   /* every fixed fault wording */
#include "velo/lang/float_ops.h"  /* velo_lang_fround (round) */
#include "velo/lang/formatlang.h" /* the format() spec-grammar core */
#include "velo/lang/int_ops.h" /* hash_i64/_bytes, iabs, imin/imax, irange_sum */
#include "velo/lang/list.h"    /* velo_lang_list_len / _get (len, join) */
#include "velo/lang/logginglang.h" /* the `logging` channel */
#include "velo/lang/native_internal.h"
#include "velo/lang/range.h" /* velo_lang_range_len (len) */
#include "velo/lang/set.h"   /* velo_lang_set (contains/len) */
#include "velo/lang/string.h" /* bytes/len (print) + velo_lang_str_cmp (min/max) */
#include "velo/lang/trap.h"     /* the numerical-guard natives */
#include "velo/lang/type.h"     /* velo_lang_type_kind_t (the arg kinds) */
#include "velo/lang/utf8.h"     /* char() validate + str(char) encode */
#include "velo/lang/velolang.h" /* velo.version() (shell-rewrite slice 2) */
#include "velo/macros.h"        /* VELO_STATIC_ASSERT_GLOBAL (the range body) */
#include "velo/memory_budget.h" /* join's scratch, charged at compile time */
#include "velo/scheduler.h"     /* the deferred-gate natives */
#include "velo/stop_signal.h"   /* velo_stop_signal_request_exit */
#include "velo/timer.h"     /* velo_clock_realtime_ns (datetime._realtime_ns) */
#include "velo/utils/log.h" /* the `logging` channel */

/* The misuse guard of native_modules.inc. */
#define VELO_NATIVE_C_FRAGMENT

/* A native's fixed fault wording, read from faultmsg.h:
 * the twin of vm.c's vm_fault_text, so a native and the C backend's
 * velo_cgfault_kind print one copy of each row. The code (ctx->error) stays
 * the caller's. */
void
nat_fault_text(velo_lang_native_ctx_t *ctx, velo_lang_fault_kind_t kind)
{
    snprintf(ctx->msg, sizeof(ctx->msg), "%s", velo_lang_fault_text(kind));
}

/* Widen an ORDERABLE argument @p v to double driven by its STATIC type @p k
 * (de-box A): int/enum/CHAR read .as.i, float reads .as.f, bool reads .as.b —
 * no runtime tag. Not "numeric": DN2 added char, which is a code point, not a
 * number — it is here because min/max ORDER chars, and .as.i already holds the
 * code point. The caller's checker guarantees a statically admitted kind (and
 * the recording checker's fully-static ANY gate rejects any un-typed value),
 * so k is always one of those FIVE; the default is unreachable and returns an
 * inert 0.0 rather than reading the runtime tag.
 *
 * THE DEFAULT IS NOT INERT IF A KIND GOES MISSING — that is exactly how the
 * char gap behaved before DN2: every char fell to 0.0, every compare tied, and
 * nat_minmax silently returned argument 0 for BOTH min and max. Adding a kind
 * to any caller's accepted set means adding its arm here. */
static double
as_double_kind(velo_lang_value_t v, velo_lang_type_kind_t k)
{
    switch (k) {
    case VELO_LT_INT:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR:
        /* A char is a CODE POINT held in .as.i, so it widens exactly like an
         * int (0..0x10FFFF is exact in a double). Without this arm it fell to
         * the 0.0 default and EVERY char compared equal, so nat_minmax never
         * moved off argument 0 — min and max both returned the first argument
         * (measured: min('a','b') and max('a','b') both 'a', while the C
         * backend folded correctly and printed 'b'; a silent VM/native
         * divergence). Unreachable before DN2 admitted char to min/max: the
         * other callers (round, chr and its unicode twin) take NUMBER args,
         * which never included char. */
        return (double)v.as.i;
    case VELO_LT_FLOAT:
        return v.as.f;
    case VELO_LT_BOOL:
        return (double)v.as.b;
    default:
        return 0.0;
    }
}

/* An int-like argument (int/char in .as.i, bool in .as.b) as its int64
 * value -- nat_minmax's all-int arm, which compares exactly where
 * as_double_kind ties past 2^53. The caller has ruled out a
 * float and a str; every other kind the checker admits to min/max is one of
 * these (an enum is not admitted; it too would read .as.i). */
static int64_t
as_int_kind(velo_lang_value_t v, velo_lang_type_kind_t k)
{
    return k == VELO_LT_BOOL ? (v.as.b ? 1 : 0) : v.as.i;
}

/* Whether native argument @p i has STATIC type kind @p tk (de-box D). The
 * checker guarantees each argument's type and rejects an `any`-typed value
 * expression outright, so the baked arg kind is always concrete for a run
 * program (velo_lang_native_arg_kind never yields VELO_LT_ANY here) — a match
 * needs no runtime tag read, and a non-matching concrete kind can't occur for a
 * checked call but returns false (the guard fires) defensively. */
bool
nat_arg_is(const velo_lang_native_ctx_t *ctx, size_t i,
           velo_lang_type_kind_t tk)
{
    return velo_lang_native_arg_kind(ctx, i) == tk;
}

/* round() returns an int (Python's round(x)). The rest of math — sqrt/sin/cos/
 * tan/exp/log/pow and floor/ceil — is NOT here: it is the `math` standard
 * library module (src/velo/lang/stdlib/math.velo), bound to libm through
 * `@native` registry rows (native_math.c). round stays a builtin because it is
 * not a plain libm rename: it rounds half-to-even, which C spells `rint`. */
static bool
nat_round(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
          velo_lang_value_t *out)
{
    (void)n;
    /* round of an int-like (int/bool/enum) is the IDENTITY, never a trip
     * through double (which lost precision past 2^53 and, once the float
     * path faulted, made round(INT64_MAX) fault in a program with no
     * float); the native emitter spells the same `(int64_t)` cast. A float
     * goes through velo_lang_fround (float_ops.h): rint (round-half-to-even
     * under the default mode, matching Python 3), then the ONE fit test
     * both backends read -- a nan/inf/|x| >= 2^63 result FAULTS
     * where the raw cast was C UB. */
    velo_lang_type_kind_t k = velo_lang_native_arg_kind(ctx, 0);
    if (k != VELO_LT_FLOAT) {
        *out =
            velo_lang_int(k == VELO_LT_BOOL ? (a[0].as.b ? 1 : 0) : a[0].as.i);
        return true;
    }
    int ok = 0;
    int64_t r = velo_lang_fround(a[0].as.f, &ok);
    if (!ok) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        nat_fault_text(ctx, VELO_LANG_FAULT_FLOAT_TO_INT);
        return false;
    }
    *out = velo_lang_int(r);
    return true;
}

/* abs() preserves the numeric kind (int->int without a double round-trip). */
static bool
nat_abs(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
        velo_lang_value_t *out)
{
    (void)n;
    /* Dispatch on the arg's STATIC type (de-box A): a float reads .as.f, a bool
     * .as.b, an int/enum .as.i — no runtime tag. The checker guarantees a
     * numeric arg (and rejects an any-typed one), so k is always float/bool/
     * int/enum; anything else (int/enum) takes the int branch. */
    velo_lang_type_kind_t k = velo_lang_native_arg_kind(ctx, 0);
    velo_lang_value_kind_t vk = (k == VELO_LT_FLOAT)  ? VELO_LANG_FLOAT
                                : (k == VELO_LT_BOOL) ? VELO_LANG_BOOL
                                                      : VELO_LANG_INT;
    switch (vk) {
    case VELO_LANG_FLOAT:
        *out = velo_lang_float(fabs(a[0].as.f));
        break;
    case VELO_LANG_BOOL:
        *out = velo_lang_int(a[0].as.b ? 1 : 0);
        break;
    default: /* INT */
        /* velo_lang_iabs (int_ops.h): abs(INT64_MIN) WRAPS to
         * INT64_MIN on both backends; the raw negation was UB
         * here (the velo binary has no -fwrapv). */
        *out = velo_lang_int(velo_lang_iabs(a[0].as.i));
        break;
    }
    return true;
}

/* min()/max() return the winning argument, preserving its kind (Python-style).
 */
static bool
nat_minmax(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
           bool want_max, velo_lang_value_t *out)
{
    size_t best = 0;
    /* min/max over STRINGS (DG3a): the checker guarantees ALL-str when any
     * argument is (mixed rejects), so arg 0's static kind decides the
     * whole call. velo_lang_str_cmp is THE one byte-lexicographic ordering
     * (string.h) — the same compare the VM's `<` opcode runs, so
     * min(a, b) agrees with `a < b` by construction. */
    if (velo_lang_native_arg_kind(ctx, 0) == VELO_LT_STRING) {
        for (size_t i = 1; i < n; i++) {
            int c = velo_lang_str_cmp(a[i].as.str, a[best].as.str);
            if (want_max ? (c > 0) : (c < 0)) {
                best = i;
            }
        }
        *out = a[best];
        return true;
    }
    /* An ALL-int-like call (int/bool/char/enum, no float) compares AS
     * INTEGERS through velo_lang_imin/imax (int_ops.h) -- the
     * double widening below tied distinct ints past 2^53, so the first
     * argument won on both backends. velo_cgmin/max_i64 call the same
     * helpers. Ties keep the earlier argument (strict compare). */
    bool all_int = true;
    for (size_t i = 0; i < n; i++) {
        if (velo_lang_native_arg_kind(ctx, i) == VELO_LT_FLOAT) {
            all_int = false;
            break;
        }
    }
    if (all_int) {
        int64_t bi = as_int_kind(a[0], velo_lang_native_arg_kind(ctx, 0));
        for (size_t i = 1; i < n; i++) {
            int64_t x = as_int_kind(a[i], velo_lang_native_arg_kind(ctx, i));
            int64_t w =
                want_max ? velo_lang_imax(bi, x) : velo_lang_imin(bi, x);
            if (w != bi) {
                best = i;
                bi = w;
            }
        }
        *out = a[best];
        return true;
    }
    /* A float call (the checker rejects a MIXED int/float one, so every
     * argument is a float here): each widens by its own static type (de-box
     * A) and compares as double, with no runtime tag read. */
    double b = as_double_kind(a[0], velo_lang_native_arg_kind(ctx, 0));
    for (size_t i = 1; i < n; i++) {
        double x = as_double_kind(a[i], velo_lang_native_arg_kind(ctx, i));
        if (want_max ? (x > b) : (x < b)) {
            best = i;
            b = x;
        }
    }
    *out = a[best];
    return true;
}

static bool
nat_min(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
        velo_lang_value_t *out)
{
    return nat_minmax(ctx, a, n, false, out);
}

static bool
nat_max(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
        velo_lang_value_t *out)
{
    return nat_minmax(ctx, a, n, true, out);
}

/* ---- the render adapter: the VM's value layer onto THE walker ----
 * (velo/lang/render.h). The walk itself -- every spelling, the
 * container grammar, the quoting rule, the fault stop -- lives in the header
 * both backends compile; what is the VM's is below: a tagged value's SLOT,
 * and the element columns behind a wrapper object (the body after its owner
 * word). The executor's half (a struct's `__str__`, an enum's string form)
 * arrives as the ops record the VM passes explicitly (vm.c), which replaced
 * the thread-local render / enum / str hooks. */

/* The SLOT of value @p v read by its static @p kind -- what the walker
 * reads: an int/bool/char/enum its integer, a float its bits, a str/bytes
 * its embedded velo_cgstr, a heap object its pointer, and a CELL kind the
 * address of its {tag, obj} pair -- @p v's VIEW, `velo_lang_view_cell`, which
 * the walker reads through; the pointed-to cell outlives the render (a print
 * argument's pair on the operand stack, which a `__str__` sub-VM never
 * touches). No tag read. */
static int64_t
render_slot_of_value(const velo_lang_value_t *v, velo_lang_type_kind_t kind)
{
    switch (kind) {
    case VELO_LT_INT:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR:
        return v->as.i;
    case VELO_LT_BOOL:
        return v->as.b ? 1 : 0;
    case VELO_LT_FLOAT:
        return velo_cg_f64_to_slot(v->as.f);
    case VELO_LT_NONE:
        return 0;
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
        /* The embedded velo_cgstr: the pointee a native slot holds too;
         * NULL for a NULL string. */
        return (int64_t)(uintptr_t)velo_lang_string_body(v->as.str);
    case VELO_LT_SUM:
    case VELO_LT_PROTOCOL:
    case VELO_LT_ERRUNION:
    case VELO_LT_OPTIONAL:
    case VELO_LT_ANY:
    case VELO_LT_VAR:
        /* A cell kind: the value's VIEW is the address of its {tag, obj}
         * pair (DEC-72-S5-1; vm.c asserts the object word at +8 beside
         * cgstruct.h's reader). */
        return (int64_t)(uintptr_t)velo_lang_view_cell(*v);
    default:
        /* Every other kind is a heap object: its pointer, read through the
         * union's common prefix (value.h's `obj`), never a field. */
        return (int64_t)(uintptr_t)v->as.obj;
    }
}

void
velo_lang_render_body_of(void *ctx, const velo_lang_render_desc_t *d,
                         int64_t slot, velo_lang_render_body_t *out)
{
    (void)ctx;
    switch (d->velo__kind) {
    case VELO_LT_LIST:
    case VELO_LT_TUPLE: { /* a tuple shares the list representation */
        const struct velo_lang_list *l =
            (const struct velo_lang_list *)(uintptr_t)slot;
        out->velo__items = l->body.velo__items;
        out->velo__len = l->body.velo__len;
        return;
    }
    case VELO_LT_DICT: {
        const struct velo_lang_dict *m =
            (const struct velo_lang_dict *)(uintptr_t)slot;
        out->velo__items = m->keys.velo__items;
        out->velo__values = m->values;
        out->velo__len = m->keys.velo__len;
        return;
    }
    case VELO_LT_SET: {
        const struct velo_lang_set *st =
            (const struct velo_lang_set *)(uintptr_t)slot;
        out->velo__items = st->body.velo__items;
        out->velo__len = st->body.velo__len;
        return;
    }
    default: { /* VELO_LT_RANGE: {start, stop, step}, three int64 in a row */
        const struct velo_lang_range *r =
            (const struct velo_lang_range *)(uintptr_t)slot;
        out->velo__items = &r->start;
        out->velo__len = 3;
        return;
    }
    }
}

/* A range's three fields are the walker's three-slot body. */
VELO_STATIC_ASSERT_GLOBAL(offsetof(struct velo_lang_range, stop) ==
                                  offsetof(struct velo_lang_range, start) + 8 &&
                              offsetof(struct velo_lang_range, step) ==
                                  offsetof(struct velo_lang_range, start) + 16,
                          range_fields_are_three_consecutive_slots);

bool
velo_lang_render_line(char **out_buf, size_t *out_len,
                      const velo_lang_render_ops_t *ops,
                      const velo_lang_value_t *a,
                      const velo_lang_render_desc_t *const *descs, size_t n,
                      const velo_cgstr *sep, const velo_cgstr *end)
{
    /* PORTABLE, and it has to be: a POSIX-only open_memstream would make
     * `print(…, file=f)` fail on Windows at run time, which the VM's caller
     * reports as an OOM with no message. */
    int64_t stack_slots[8];
    int64_t *slots = n <= 8 ? stack_slots : malloc(n * sizeof *slots);
    if (slots == NULL) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        /* every printed argument's type is recorded */
        assert(descs != NULL && descs[i] != NULL);
        /* a pointer-payload optional's value is its payload's (or None) */
        const velo_lang_render_desc_t *d =
            velo_lang_render_desc_is_ptr_optional(descs[i])
                ? descs[i]->velo__elem
                : descs[i];
        slots[i] = render_slot_of_value(&a[i], d->velo__kind);
    }
    /* The heap, through the compile-time budget: a rendering's length is
     * not bounded by the bytes it renders (one string listed many times).
     * The caller frees the line with velo_memory_budget_free. */
    velo_lang_render_sink_t sink = {0};
    velo_lang_render_sink_init(&sink, velo_memory_budget_grow, NULL);
    velo_lang_render_slots_sep(&sink, ops, descs, NULL, slots, n, sep, end);
    if (slots != stack_slots) {
        free(slots);
    }
    if (sink.velo__oom) {
        velo_memory_budget_free(sink.velo__buf);
        return false;
    }
    *out_buf = sink.velo__buf;
    *out_len = sink.velo__len;
    return true;
}

/* ---- conversions + len (folded in from bespoke opcodes) ---- */

/* The container VALUE kind a collection builtin (len/`in`) reads, from its
 * argument's STATIC type @p k (de-box A): list/tuple share the list rep, else
 * the matching container. VELO_LANG_NONE for an unresolved kind (VELO_LT_ANY,
 * the residue) — the caller then reads the runtime tag; no container maps to
 * NONE, so it is an unambiguous "fall back to the tag" sentinel. */
static velo_lang_value_kind_t
container_value_kind(velo_lang_type_kind_t k)
{
    switch (k) {
    case VELO_LT_LIST:
    case VELO_LT_TUPLE:
        return VELO_LANG_LIST;
    case VELO_LT_STRING:
    case VELO_LT_BYTES: /* the same runtime object */
        return VELO_LANG_STRING;
    case VELO_LT_DICT:
        return VELO_LANG_DICT;
    case VELO_LT_SET:
        return VELO_LANG_SET;
    case VELO_LT_CHAN:
        return VELO_LANG_CHAN;
    case VELO_LT_RANGE:
        return VELO_LANG_RANGE;
    case VELO_LT_ARRAY:
        return VELO_LANG_ARRAY;
    default:
        return VELO_LANG_NONE;
    }
}

static bool
nat_len(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
        velo_lang_value_t *out)
{
    (void)n;
    /* Dispatch on the argument's STATIC container kind (de-box A): the checker
     * guarantees a container/string arg (never an any residue), so the baked
     * kind is always concrete and no runtime tag is read. */
    velo_lang_value_kind_t vk =
        container_value_kind(velo_lang_native_arg_kind(ctx, 0));
    switch (vk) {
    case VELO_LANG_LIST:
        *out = velo_lang_int((int64_t)velo_lang_list_len(a[0].as.list));
        break;
    case VELO_LANG_STRING:
        *out = velo_lang_int((int64_t)velo_lang_str_len(a[0].as.str));
        break;
    case VELO_LANG_DICT:
        *out = velo_lang_int((int64_t)velo_lang_dict_count(a[0].as.dict));
        break;
    case VELO_LANG_SET:
        *out = velo_lang_int((int64_t)velo_lang_set_count(a[0].as.set));
        break;
    case VELO_LANG_CHAN:
        *out = velo_lang_int((int64_t)velo_chan_len(a[0].as.chan));
        break;
    case VELO_LANG_RANGE:
        *out = velo_lang_int(velo_lang_range_len(a[0].as.range));
        break;
    case VELO_LANG_ARRAY:
        /* AXIS 0, not the element total. `len` everywhere else
         * in this language answers "how many things does one index reach", and
         * for a rank-n tensor that is the leading extent — the same answer
         * numpy and PyTorch give, and the same one a rank-1 Array has always
         * given, since there axis 0 IS the whole block. The C backend emits
         * `->velo__shape[0]` for exactly this reason. */
        *out = velo_lang_int(a[0].as.array->shape[0]);
        break;
    default:
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg),
                 "len() requires an Array, list, string, dict, set, channel, "
                 "or range");
        return false;
    }
    return true;
}

/* append(xs, v): grow the list in place (the type checker validates that v fits
 * the element type). Returns None. */
static bool
nat_append(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
           velo_lang_value_t *out)
{
    (void)n;
    if (!nat_arg_is(ctx, 0, VELO_LT_LIST)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "append() requires a list");
        return false;
    }
    /* Into the list's slot whatever its width: a cell element (a sum /
     * protocol list) takes the argument as a cell -- its own, or a
     * bare argument widened by its static kind. */
    struct velo_lang_list *al = a[0].as.list;
    bool cell_slot = velo_lang_slot_is_cell(al->elem_kind) ||
                     velo_lang_slot_is_cell(velo_lang_native_arg_kind(ctx, 1));
    if (!(cell_slot ? velo_lang_list_append_cell(
                          al, velo_lang_native_arg_cell(ctx, a, 1))
                    : velo_lang_list_append(al, a[1]))) {
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        return false;
    }
    *out = velo_lang_none();
    return true;
}

/* insert(xs, i, v): Python's position rule (velo_cglist_insert_pos); a
 * cell-kind list takes the value as a cell. Returns None. */
static bool
nat_insert(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
           velo_lang_value_t *out)
{
    (void)n;
    if (!nat_arg_is(ctx, 0, VELO_LT_LIST)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "insert() requires a list");
        return false;
    }
    struct velo_lang_list *al = a[0].as.list;
    bool cell_slot = velo_lang_slot_is_cell(al->elem_kind) ||
                     velo_lang_slot_is_cell(velo_lang_native_arg_kind(ctx, 2));
    if (!(cell_slot ? velo_lang_list_insert_cell(
                          al, a[1].as.i, velo_lang_native_arg_cell(ctx, a, 2))
                    : velo_lang_list_insert(al, a[1].as.i, a[2]))) {
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        return false;
    }
    *out = velo_lang_none();
    return true;
}

/* sum(it, start): a List or Set body through the shared folds
 * (velo_cglist_sum_i64 / _f64 / _i64_f64), a range in closed form
 * (velo_lang_irange_sum) or, with a float start, element by element
 * (velo_lang_irange_sum_f64). The checker always supplies start, whose kind
 * (after its widening) picks an int or a float result; a float list always
 * has a float start. An int or float list is always bare-stamped, so
 * anything else is refused loudly. */
static bool
nat_sum(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
        velo_lang_value_t *out)
{
    (void)n;
    bool fl = velo_lang_native_arg_kind(ctx, 1) == VELO_LT_FLOAT;
    if (nat_arg_is(ctx, 0, VELO_LT_RANGE)) {
        const struct velo_lang_range *r = a[0].as.range;
        int64_t len = velo_lang_range_len(r);
        *out = fl ? velo_lang_float(velo_lang_irange_sum_f64(r->start, r->step,
                                                             len, a[1].as.f))
                  : velo_lang_int(velo_lang_irange_sum(r->start, r->step, len,
                                                       a[1].as.i));
        return true;
    }
    const velo_list_i64 *body = NULL;
    bool fl_elem = false;
    if (nat_arg_is(ctx, 0, VELO_LT_SET)) {
        body = &a[0].as.set->body;
    } else if (nat_arg_is(ctx, 0, VELO_LT_LIST) &&
               a[0].as.list->kinds == NULL &&
               !velo_lang_slot_is_cell(a[0].as.list->elem_kind)) {
        body = &a[0].as.list->body;
        fl_elem = a[0].as.list->elem_kind == VELO_LT_FLOAT;
    }
    if (body == NULL || (fl_elem && !fl)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg),
                 "sum() requires a list, a set of int or a range");
        return false;
    }
    if (!fl) {
        *out = velo_lang_int(velo_cglist_sum_i64(body, a[1].as.i));
    } else {
        *out =
            velo_lang_float(fl_elem ? velo_cglist_sum_f64(body, a[1].as.f)
                                    : velo_cglist_sum_i64_f64(body, a[1].as.f));
    }
    return true;
}

/* extend(xs, ys): append ys's elements as of the call
 * (velo_lang_list_extend). Returns None. */
static bool
nat_extend(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
           velo_lang_value_t *out)
{
    (void)n;
    if (!nat_arg_is(ctx, 0, VELO_LT_LIST) ||
        !nat_arg_is(ctx, 1, VELO_LT_LIST)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "extend() requires two lists");
        return false;
    }
    if (!velo_lang_list_extend(a[0].as.list, a[1].as.list)) {
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        return false;
    }
    *out = velo_lang_none();
    return true;
}

static bool
nat_str(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
        velo_lang_value_t *out)
{
    (void)n;
    struct velo_lang_string *s;
    /* A struct/protocol/sum stringifies via its (variant's) `__str__` (de-box
     * D: the static arg kind, no runtime tag). A struct reference is nullable,
     * so a struct-typed None (the NULL pointer, Phase 3) is NOT a struct here
     * — it renders "None" through from_value below. */
    velo_lang_type_kind_t k0 = velo_lang_native_arg_kind(ctx, 0);
    /* a protocol's or sum's view is its cell: read its object word
     * (DEC-72-S5-1) */
    struct velo_lang_struct *s0 =
        velo_lang_native_arg_payload(ctx, a, 0).as.strct;
    bool is_struct =
        (k0 == VELO_LT_STRUCT || k0 == VELO_LT_PROTOCOL || k0 == VELO_LT_SUM) &&
        s0 != NULL;
    if (is_struct) {
        /* A struct stringifies through THE walker's struct arm (render.h):
         * its `__str__` via the executor's ops record, else the opaque
         * `#<Name>` form -- the same callee `print` renders it by. If
         * `__str__` faults, the fault is latched in the executor ctx; return
         * a placeholder and let the caller bail on its own fault flag. */
        velo_lang_render_desc_t d = {0};
        d.velo__kind = VELO_LT_STRUCT;
        velo_lang_render_sink_t sink = {0};
        velo_lang_render_sink_init(&sink, velo_memory_budget_grow, NULL);
        velo_lang_render_slot(&sink, ctx->render, &d, (int64_t)(uintptr_t)s0,
                              false);
        if (ctx->render != NULL && ctx->render->velo__faulted != NULL &&
            ctx->render->velo__faulted(ctx->render->velo__ctx)) {
            velo_memory_budget_free(sink.velo__buf);
            *out = velo_lang_none();
            return true;
        }
        if (sink.velo__oom) {
            velo_memory_budget_free(sink.velo__buf);
            nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
            return false;
        }
        s = velo_lang_string_new(ctx->strings, sink.velo__buf, sink.velo__len);
        velo_memory_budget_free(sink.velo__buf);
    } else if (k0 == VELO_LT_ARRAY) {
        /* str(Array[U8]) is a COPY OF THE BYTES. The
         * checker admits only a rank-1 U8 array here.
         *
         * A STRIDED VIEW IS COPIED THROUGH ITS STRIDES, not refused: `str()`
         * is a READ, so the correct value exists for `b.slice[0, 8, 2]()`
         * exactly as it does for the whole block, and answering "" would be a
         * silent wrong answer (review Should-fix — it was one). Only the
         * `@extern` boundary refuses a strided view, and it must, because
         * there the callee is handed a bare pointer and a length.
         * velo_tensor_ref_is_byte_block picks the memcpy fast path; the slow
         * path is the tensor family's own walk, so "logical element order"
         * has one definition here and in every kernel. The C backend's
         * velo_cgstr_from_u8_array is the mirror, down to the fast path. */
        const struct velo_lang_array *ab = a[0].as.array;
        if (ab == NULL || ab->data == NULL) {
            s = nat_str_dup(ctx, "", 0);
        } else {
            velo_tensor_ref_t r;
            r.data = ab->data;
            r.shape = ab->shape;
            r.strides = ab->strides;
            r.off = ab->offset;
            r.dtype = ab->dtype;
            r.ndim = ab->ndim;
            if (velo_tensor_ref_is_byte_block(&r)) {
                s = nat_str_dup(ctx, (const char *)(ab->data + ab->offset),
                                ab->count);
            } else {
                size_t n = ab->count;
                char *tmp = (char *)malloc(n > 0 ? n : 1);
                if (tmp == NULL) {
                    ctx->error = VELO_ERROR_OUT_OF_MEMORY;
                    snprintf(ctx->msg, sizeof(ctx->msg),
                             "str(): out of memory copying %zu bytes", n);
                    return false;
                }
                bool contig = velo_tensor_ref_contiguous(&r);
                for (size_t k = 0; k < n; k++) {
                    tmp[k] =
                        (char)ab->data[velo_tensor_lin(&r, (int64_t)k, contig)];
                }
                s = nat_str_dup(ctx, tmp, n);
                free(tmp);
            }
        }
    } else if (k0 == VELO_LT_CHAR) {
        /* A char is a code point (int-represented); str(c) is its UTF-8
         * encoding (1..4 bytes), NOT the decimal of the code point. */
        char buf[4];
        int nb = velo_utf8_encode(a[0].as.i, buf);
        if (nb == 0) {
            ctx->error = VELO_ERROR_LANG_RUNTIME;
            snprintf(ctx->msg, sizeof(ctx->msg),
                     "str(): not a valid char (code point out of range)");
            return false;
        }
        s = nat_str_dup(ctx, buf, (size_t)nb);
    } else if (k0 == VELO_LT_STRING && a[0].as.str == NULL) {
        /* a `str | None` slot holding None (the NULL string) */
        s = nat_str_dup(ctx, "None", 4);
    } else {
        s = velo_lang_string_from_value(ctx->strings, a[0], k0);
    }
    if (s == NULL) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg), "cannot convert to str");
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

static bool
nat_int(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
        velo_lang_value_t *out)
{
    if (n == 2) {
        /* int(s, base): the checker admits a str and an int only. */
        int64_t iv = 0;
        if (velo_lang_str_to_int_base(a[0].as.str, a[1].as.i, &iv) !=
            VELO_LANG_CONV_OK) {
            ctx->error = VELO_ERROR_PARSE_INT;
            ctx->expected = true;
            snprintf(ctx->msg, sizeof(ctx->msg),
                     "cannot parse int() from string");
            return false;
        }
        *out = velo_lang_int(iv);
        return true;
    }
    /* int(c) of a char is its code point — a char is int-represented, so this
     * is the identity (no parse, no fault). */
    if (velo_lang_native_arg_kind(ctx, 0) == VELO_LT_CHAR) {
        *out = velo_lang_int(a[0].as.i);
        return true;
    }
    int64_t v = 0;
    velo_lang_conv_t rc =
        velo_lang_value_to_int(a[0], velo_lang_native_arg_kind(ctx, 0), &v);
    if (rc != VELO_LANG_CONV_OK) {
        if (rc == VELO_LANG_CONV_BAD_STRING) {
            /* The EXPECTED half of `int ! ValueError`: a string that does
             * not parse (or overflows int64) is a condition of the input,
             * not a bug. */
            ctx->error = VELO_ERROR_PARSE_INT;
            ctx->expected = true;
            snprintf(ctx->msg, sizeof(ctx->msg),
                     "cannot parse int() from string");
        } else if (rc == VELO_LANG_CONV_BAD_FLOAT) {
            /* A float no int64 holds (nan, inf, |x| >= 2^63) is a FAULT,
             * not the expected half of an error union ):
             * the one row both backends print. */
            ctx->error = VELO_ERROR_LANG_RUNTIME;
            nat_fault_text(ctx, VELO_LANG_FAULT_FLOAT_TO_INT);
        } else {
            ctx->error = VELO_ERROR_LANG_RUNTIME;
            snprintf(ctx->msg, sizeof(ctx->msg), "cannot convert to int");
        }
        return false;
    }
    *out = velo_lang_int(v);
    return true;
}

static bool
nat_float(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
          velo_lang_value_t *out)
{
    (void)n;
    double v = 0.0;
    velo_lang_conv_t rc =
        velo_lang_value_to_float(a[0], velo_lang_native_arg_kind(ctx, 0), &v);
    if (rc != VELO_LANG_CONV_OK) {
        if (rc == VELO_LANG_CONV_BAD_STRING) {
            ctx->error = VELO_ERROR_PARSE_FLOAT;
            ctx->expected = true;
            snprintf(ctx->msg, sizeof(ctx->msg),
                     "cannot parse float() from string");
        } else {
            ctx->error = VELO_ERROR_LANG_RUNTIME;
            snprintf(ctx->msg, sizeof(ctx->msg), "cannot convert to float");
        }
        return false;
    }
    *out = velo_lang_float(v);
    return true;
}

/* ---- string builtins (str -> str/int/bool; Python-like free functions) ----
 */

/* Build a fresh pooled string of @p len bytes copied from @p src. NULL on
 * OOM. A transform that writes the bytes itself mints through str_mint. */
struct velo_lang_string *
nat_str_dup(velo_lang_native_ctx_t *ctx, const char *src, size_t len)
{
    struct velo_lang_string *s = velo_lang_string_new(ctx->strings, src, len);
    if (s == NULL) {
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
    }
    return s;
}

/* Mint a fresh pooled string of @p len UNINITIALISED bytes the caller fills
 * in full, and hand back its WRITABLE bytes in @p *bytes, before the string
 * escapes (the mint API,
 * string.h). NULL on OOM. */
static struct velo_lang_string *
str_mint(velo_lang_native_ctx_t *ctx, size_t len, char **bytes)
{
    struct velo_lang_string *s =
        velo_lang_string_alloc(ctx->strings, len, bytes);
    if (s == NULL) {
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
    }
    return s;
}

/* format(value, spec) -> str: dispatch on the VALUE's
 * static kind (de-box D, mirroring nat_str) and hand off to the ONE shared
 * spec-grammar core (formatlang.h) both backends call — the C backend's three
 * velo_cg_format_* wrappers are the SAME code path, so a spec cannot be
 * formatted two different ways. */
static bool
nat_format(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
           velo_lang_value_t *out)
{
    (void)n;
    velo_lang_type_kind_t k0 = velo_lang_native_arg_kind(ctx, 0);
    velo_fmt_kind_t kind;
    if (k0 == VELO_LT_FLOAT) {
        kind = VELO_FMT_FLOAT;
    } else if (k0 == VELO_LT_STRING) {
        kind = VELO_FMT_STR;
    } else if (k0 == VELO_LT_INT) {
        kind = VELO_FMT_INT;
    } else {
        /* VELO_NAT_ARG_FORMAT_SPEC admits TY_ANY for arg 0 (as every arg-kind
         * check does), so an untyped call — no arg_kinds recording, or a node
         * whose rtype was never stamped — reaches here with k0 == VELO_LT_ANY.
         * Guessing INT would read a[0].as.i off a value that might be a
         * pointer (str) and print garbage; the house rule for an unreachable
         * static kind is to say so, not guess (as_double_kind's own doc: "ANY
         * as unreachable" — a review caught this reading VELO_LT_ANY as INT).
         */
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg),
                 "format(): value must be int, float, or str");
        return false;
    }
    char buf[VELO_LANG_FORMAT_MAX + 64];
    long len = velo_lang_format_run(
        buf, sizeof(buf), kind, kind == VELO_FMT_INT ? a[0].as.i : 0,
        kind == VELO_FMT_FLOAT ? a[0].as.f : 0.0,
        kind == VELO_FMT_STR ? velo_lang_str_bytes(a[0].as.str) : NULL,
        kind == VELO_FMT_STR ? velo_lang_str_len(a[0].as.str) : 0,
        velo_lang_str_bytes(a[1].as.str), velo_lang_str_len(a[1].as.str),
        ctx->msg, sizeof(ctx->msg));
    if (len < 0) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        return false;
    }
    struct velo_lang_string *s = nat_str_dup(ctx, buf, (size_t)len);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

/* The str methods below are thin wrappers over the span core (cgstr.h): its
 * ASCII class and case tables (velo_cg_cp_*), search, strip, replace and
 * join are the SAME functions the C backend's velo_cgstr_* helpers call.
 * Each wrapper only mints the pooled result. */

static bool
nat_upper(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
          velo_lang_value_t *out)
{
    (void)n;
    const struct velo_lang_string *src = a[0].as.str;
    char *dst = NULL;
    struct velo_lang_string *s = str_mint(ctx, velo_lang_str_len(src), &dst);
    if (s == NULL) {
        return false;
    }
    velo_cgstr_span_upper(dst, velo_lang_str_bytes(src),
                          (int64_t)velo_lang_str_len(src));
    *out = velo_lang_string_value(s);
    return true;
}

static bool
nat_lower(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
          velo_lang_value_t *out)
{
    (void)n;
    const struct velo_lang_string *src = a[0].as.str;
    char *dst = NULL;
    struct velo_lang_string *s = str_mint(ctx, velo_lang_str_len(src), &dst);
    if (s == NULL) {
        return false;
    }
    velo_cgstr_span_lower(dst, velo_lang_str_bytes(src),
                          (int64_t)velo_lang_str_len(src));
    *out = velo_lang_string_value(s);
    return true;
}

/* strip/lstrip/rstrip(s[, chars]): the span core's trim (cgstr.h); no
 * @p chars is the whitespace set. */
static bool
trim_native(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
            velo_lang_value_t *out, bool left, bool right)
{
    const struct velo_lang_string *s = a[0].as.str;
    const struct velo_lang_string *cs = n > 1 ? a[1].as.str : NULL;
    int64_t lo = 0;
    int64_t hi = 0;
    velo_cgstr_span_trim_bounds(
        velo_lang_str_bytes(s), (int64_t)velo_lang_str_len(s),
        cs == NULL ? NULL : velo_lang_str_bytes(cs),
        cs == NULL ? 0 : (int64_t)velo_lang_str_len(cs), left, right, &lo, &hi);
    struct velo_lang_string *r =
        nat_str_dup(ctx, velo_lang_str_bytes(s) + lo, (size_t)(hi - lo));
    if (r == NULL) {
        return false;
    }
    *out = velo_lang_string_value(r);
    return true;
}

static bool
nat_strip(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
          velo_lang_value_t *out)
{
    return trim_native(ctx, a, n, out, true, true);
}

static bool
nat_lstrip(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
           velo_lang_value_t *out)
{
    return trim_native(ctx, a, n, out, true, false);
}

static bool
nat_rstrip(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
           velo_lang_value_t *out)
{
    return trim_native(ctx, a, n, out, false, true);
}

/* removeprefix/removesuffix(s, p): s without p when it starts/ends with it. */
static bool
nat_removeprefix(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)n;
    const struct velo_lang_string *s = a[0].as.str;
    const struct velo_lang_string *p = a[1].as.str;
    size_t cut = velo_cgstr_span_startswith(
                     velo_lang_str_bytes(s), (int64_t)velo_lang_str_len(s),
                     velo_lang_str_bytes(p), (int64_t)velo_lang_str_len(p))
                     ? velo_lang_str_len(p)
                     : 0;
    struct velo_lang_string *r = nat_str_dup(ctx, velo_lang_str_bytes(s) + cut,
                                             velo_lang_str_len(s) - cut);
    if (r == NULL) {
        return false;
    }
    *out = velo_lang_string_value(r);
    return true;
}

static bool
nat_removesuffix(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                 size_t n, velo_lang_value_t *out)
{
    (void)n;
    const struct velo_lang_string *s = a[0].as.str;
    const struct velo_lang_string *p = a[1].as.str;
    size_t cut = velo_cgstr_span_endswith(
                     velo_lang_str_bytes(s), (int64_t)velo_lang_str_len(s),
                     velo_lang_str_bytes(p), (int64_t)velo_lang_str_len(p))
                     ? velo_lang_str_len(p)
                     : 0;
    struct velo_lang_string *r =
        nat_str_dup(ctx, velo_lang_str_bytes(s), velo_lang_str_len(s) - cut);
    if (r == NULL) {
        return false;
    }
    *out = velo_lang_string_value(r);
    return true;
}

/* title/capitalize/swapcase(s): the span core's same-length case maps. */
static bool
case_map_native(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                velo_lang_value_t *out,
                void (*map)(char *, const char *, int64_t))
{
    const struct velo_lang_string *src = a[0].as.str;
    char *dst = NULL;
    struct velo_lang_string *s = str_mint(ctx, velo_lang_str_len(src), &dst);
    if (s == NULL) {
        return false;
    }
    map(dst, velo_lang_str_bytes(src), (int64_t)velo_lang_str_len(src));
    *out = velo_lang_string_value(s);
    return true;
}

static bool
nat_title(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
          velo_lang_value_t *out)
{
    (void)n;
    return case_map_native(ctx, a, out, velo_cgstr_span_title);
}

static bool
nat_capitalize(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out)
{
    (void)n;
    return case_map_native(ctx, a, out, velo_cgstr_span_capitalize);
}

static bool
nat_swapcase(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
             velo_lang_value_t *out)
{
    (void)n;
    return case_map_native(ctx, a, out, velo_cgstr_span_swapcase);
}

static bool
nat_islower(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
            velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_bool(velo_cgstr_span_is_cased(
        velo_lang_str_bytes(a[0].as.str),
        (int64_t)velo_lang_str_len(a[0].as.str), false));
    return true;
}

static bool
nat_isupper(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
            velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_bool(velo_cgstr_span_is_cased(
        velo_lang_str_bytes(a[0].as.str),
        (int64_t)velo_lang_str_len(a[0].as.str), true));
    return true;
}

static bool
nat_find(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
         velo_lang_value_t *out)
{
    (void)ctx;
    *out = velo_lang_int(velo_cgstr_span_find_from(
        velo_lang_str_bytes(a[0].as.str),
        (int64_t)velo_lang_str_len(a[0].as.str),
        velo_lang_str_bytes(a[1].as.str),
        (int64_t)velo_lang_str_len(a[1].as.str), n > 2 ? a[2].as.i : 0));
    return true;
}

static bool
nat_rfind(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
          velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(
        velo_cgstr_span_rfind(velo_lang_str_bytes(a[0].as.str),
                              (int64_t)velo_lang_str_len(a[0].as.str),
                              velo_lang_str_bytes(a[1].as.str),
                              (int64_t)velo_lang_str_len(a[1].as.str)));
    return true;
}

static bool
nat_count(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
          velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_int(
        velo_cgstr_span_count(velo_lang_str_bytes(a[0].as.str),
                              (int64_t)velo_lang_str_len(a[0].as.str),
                              velo_lang_str_bytes(a[1].as.str),
                              (int64_t)velo_lang_str_len(a[1].as.str)));
    return true;
}

/* index/rindex(s, sub): find/rfind that FAULT on a miss (Python's
 * ValueError), as velo_cgstr_index / _rindex do natively. */
static bool
nat_index(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
          velo_lang_value_t *out)
{
    if (!nat_find(ctx, a, n, out)) {
        return false;
    }
    if (out->as.i < 0) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        nat_fault_text(ctx, VELO_LANG_FAULT_SUBSTRING_NOT_FOUND);
        return false;
    }
    return true;
}

static bool
nat_rindex(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
           velo_lang_value_t *out)
{
    if (!nat_rfind(ctx, a, n, out)) {
        return false;
    }
    if (out->as.i < 0) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        nat_fault_text(ctx, VELO_LANG_FAULT_SUBSTRING_NOT_FOUND);
        return false;
    }
    return true;
}

/* ljust/rjust/center(s, width[, fill]) and zfill(s, width): the span core's
 * justify (cgstr.h), as velo_cgstr_justify / velo_cgstr_zfill do natively. */
static bool
just_native(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
            velo_lang_value_t *out, velo_cgstr_just_t how, bool zfill)
{
    const struct velo_lang_string *s = a[0].as.str;
    int64_t width = a[1].as.i;
    const char *fb = " ";
    int64_t fl = 1;
    char cbuf[4];
    if (zfill) {
        fb = "0";
    } else if (n > 2 && velo_lang_native_arg_kind(ctx, 2) == VELO_LT_CHAR) {
        fl = velo_utf8_encode(a[2].as.i, cbuf);
        fb = cbuf;
    } else if (n > 2) {
        fb = velo_lang_str_bytes(a[2].as.str);
        fl = (int64_t)velo_lang_str_len(a[2].as.str);
    }
    if (velo_cgstr_span_nchars(fb, fl) != 1) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        nat_fault_text(ctx, VELO_LANG_FAULT_FILL_NOT_ONE_CHAR);
        return false;
    }
    const char *sb = velo_lang_str_bytes(s);
    int64_t slen = (int64_t)velo_lang_str_len(s);
    int64_t pad = velo_cgstr_span_pad(velo_cgstr_span_nchars(sb, slen), width);
    int64_t len = velo_cgstr_span_just_len(slen, pad, fl);
    if (len < 0) {
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        return false;
    }
    char *dst = NULL;
    struct velo_lang_string *r = str_mint(ctx, (size_t)len, &dst);
    if (r == NULL) {
        return false;
    }
    (void)(zfill ? velo_cgstr_span_zfill_fill(dst, sb, slen, pad)
                 : velo_cgstr_span_just_fill(dst, sb, slen, pad, fb, fl, how,
                                             width));
    *out = velo_lang_string_value(r);
    return true;
}

static bool
nat_ljust(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
          velo_lang_value_t *out)
{
    return just_native(ctx, a, n, out, VELO_CGSTR_JUST_LEFT, false);
}

static bool
nat_rjust(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
          velo_lang_value_t *out)
{
    return just_native(ctx, a, n, out, VELO_CGSTR_JUST_RIGHT, false);
}

static bool
nat_center(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
           velo_lang_value_t *out)
{
    return just_native(ctx, a, n, out, VELO_CGSTR_JUST_CENTER, false);
}

static bool
nat_zfill(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
          velo_lang_value_t *out)
{
    return just_native(ctx, a, n, out, VELO_CGSTR_JUST_LEFT, true);
}

static bool
nat_contains(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
             velo_lang_value_t *out)
{
    /* a `T | None` key's cell (velo_lang_native_arg_key) */
    velo_lang_cell_t kc;
    (void)n;
    /* `in` dispatches on the container's STATIC type (de-box A): a set does
     * membership, else substring search. The checker guarantees a set/string
     * arg (never an any residue), so no runtime tag is read. */
    velo_lang_value_kind_t vk =
        container_value_kind(velo_lang_native_arg_kind(ctx, 0));
    if (vk == VELO_LANG_SET) {
        *out = velo_lang_bool(velo_lang_set_contains(
            a[0].as.set,
            velo_lang_native_arg_key(ctx, a, 1, a[0].as.set->elem_kind, &kc),
            ctx->keyed));
        return true;
    }
    *out = velo_lang_bool(
        velo_cgstr_span_find(velo_lang_str_bytes(a[0].as.str),
                             (int64_t)velo_lang_str_len(a[0].as.str),
                             velo_lang_str_bytes(a[1].as.str),
                             (int64_t)velo_lang_str_len(a[1].as.str)) >= 0);
    return true;
}

static bool
nat_startswith(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    const struct velo_lang_string *s = a[0].as.str;
    const struct velo_lang_string *p = a[1].as.str;
    *out = velo_lang_bool(velo_cgstr_span_startswith(
        velo_lang_str_bytes(s), (int64_t)velo_lang_str_len(s),
        velo_lang_str_bytes(p), (int64_t)velo_lang_str_len(p)));
    return true;
}

static bool
nat_endswith(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
             velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    const struct velo_lang_string *s = a[0].as.str;
    const struct velo_lang_string *p = a[1].as.str;
    *out = velo_lang_bool(velo_cgstr_span_endswith(
        velo_lang_str_bytes(s), (int64_t)velo_lang_str_len(s),
        velo_lang_str_bytes(p), (int64_t)velo_lang_str_len(p)));
    return true;
}

/* The classification methods dispatch on the receiver's STATIC kind (the
 * call site's baked native_arg_kinds -- never the tag): a str
 * classifies every byte (Python `str.isX()`: non-empty AND every byte in the
 * class -- byte-level, so a one-character `s[i]` is single-character
 * classification; a `bytes` is the same runtime object); a char classifies
 * its code point. One native serves both, over the span core's tables
 * (cgstr.h) the C backend's velo_cgstr_is* / velo_cgchar_is* also use. */
static bool
class_apply(const velo_lang_native_ctx_t *ctx, const velo_lang_value_t *v,
            bool (*pred)(unsigned char))
{
    return nat_arg_is(ctx, 0, VELO_LT_STRING) ||
                   nat_arg_is(ctx, 0, VELO_LT_BYTES)
               ? velo_cgstr_span_all(velo_lang_str_bytes(v->as.str),
                                     (int64_t)velo_lang_str_len(v->as.str),
                                     pred)
               : velo_cgchar_class(v->as.i, pred);
}

static bool
nat_isdigit(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
            velo_lang_value_t *out)
{
    (void)n;
    *out = velo_lang_bool(class_apply(ctx, &a[0], velo_cg_cp_digit));
    return true;
}
static bool
nat_isalpha(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
            velo_lang_value_t *out)
{
    (void)n;
    *out = velo_lang_bool(class_apply(ctx, &a[0], velo_cg_cp_alpha));
    return true;
}
static bool
nat_isalnum(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
            velo_lang_value_t *out)
{
    (void)n;
    *out = velo_lang_bool(class_apply(ctx, &a[0], velo_cg_cp_alnum));
    return true;
}
static bool
nat_isspace(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
            velo_lang_value_t *out)
{
    (void)n;
    *out = velo_lang_bool(class_apply(ctx, &a[0], velo_cg_cp_space));
    return true;
}

/* The join getter over a VM List[str] (the span core reads each element
 * through it): a validated list, so every element is a string. */
static void
join_elem(const void *ctx, int64_t k, const char **bytes, int64_t *len)
{
    const struct velo_lang_string *e =
        velo_lang_list_get_payload((const struct velo_lang_list *)ctx,
                                   (size_t)k)
            .as.str;
    *bytes = velo_lang_str_bytes(e);
    *len = (int64_t)velo_lang_str_len(e);
}

/* sep.join(xs): the span core's size + fill pair (cgstr.h) — linear in the
 * total bytes.
 * The checker types the args (a registry row cannot express (str,
 * List[str]) — its single arg kind is ANY here); the checks below are the
 * defensive floor, not the contract, and they read the call site's baked
 * STATIC kinds, never a tag: a STRING separator and a LIST,
 * which the checker made a List[str]. */
static bool
nat_join(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
         velo_lang_value_t *out)
{
    (void)n;
    if (!nat_arg_is(ctx, 0, VELO_LT_STRING) ||
        !nat_arg_is(ctx, 1, VELO_LT_LIST)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        snprintf(ctx->msg, sizeof(ctx->msg),
                 "join() takes a str separator and a List[str]");
        return false;
    }
    const struct velo_lang_string *sep = a[0].as.str;
    const struct velo_lang_list *xs = a[1].as.list;
    /* Every element is a str: a STRING-stamped list's by the codec, and
     * a list no stamp describes (an unconstrained `[]`, an
     * ANY cell) by the call site's static `List[str]` -- the
     * cell's payload is the string pointer either way. Only an unwritten
     * slot (None, the NULL pointer) is refused, with no tag read. */
    for (size_t i = 0; i < velo_lang_list_len(xs); i++) {
        velo_lang_value_t e = velo_lang_list_get_payload(xs, i);
        if (e.as.str == NULL) {
            ctx->error = VELO_ERROR_LANG_RUNTIME;
            snprintf(ctx->msg, sizeof(ctx->msg), "join() joins a List[str]");
            return false;
        }
    }
    int64_t n_elems = (int64_t)velo_lang_list_len(xs);
    size_t total = (size_t)velo_cgstr_span_join_len(
        (int64_t)velo_lang_str_len(sep), n_elems, join_elem, xs);
    /* The joined length is not bounded by the elements' own bytes (one
     * string listed many times), so the scratch is charged too. */
    char *buf = velo_memory_budget_malloc(total + 1);
    if (buf == NULL) {
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        return false;
    }
    (void)velo_cgstr_span_join_fill(buf, velo_lang_str_bytes(sep),
                                    (int64_t)velo_lang_str_len(sep), n_elems,
                                    join_elem, xs);
    struct velo_lang_string *r = nat_str_dup(ctx, buf, total);
    velo_memory_budget_free(buf);
    if (r == NULL) {
        return false;
    }
    *out = velo_lang_string_value(r);
    return true;
}

/* replace(s, old, new): replace every non-overlapping occurrence of old,
 * through the span core's count + fill pair (cgstr.h). An empty old FAULTS
 * (DEC-533-7 (c): split()'s empty-pattern rule; a literal `""` is a compile
 * error, typecheck_call.c), as velo_cgstr_replace does natively. */
static bool
nat_replace(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
            velo_lang_value_t *out)
{
    const struct velo_lang_string *s = a[0].as.str;
    const struct velo_lang_string *o = a[1].as.str;
    const struct velo_lang_string *w = a[2].as.str;
    int64_t limit = n > 3 ? a[3].as.i : -1;
    const char *sb = velo_lang_str_bytes(s);
    const char *ob = velo_lang_str_bytes(o);
    const char *wb = velo_lang_str_bytes(w);
    int64_t slen = (int64_t)velo_lang_str_len(s);
    int64_t olen = (int64_t)velo_lang_str_len(o);
    int64_t wlen = (int64_t)velo_lang_str_len(w);
    if (olen == 0) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        nat_fault_text(ctx, VELO_LANG_FAULT_REPLACE_EMPTY_OLD);
        return false;
    }
    int64_t count = velo_cgstr_span_replace_count(sb, slen, ob, olen, limit);
    if (count == 0) {
        /* Nothing matched: a copy of s. */
        struct velo_lang_string *same = nat_str_dup(ctx, sb, (size_t)slen);
        if (same == NULL) {
            return false;
        }
        *out = velo_lang_string_value(same);
        return true;
    }
    size_t rlen = (size_t)velo_cgstr_span_replace_len(slen, olen, wlen, count);
    /* Minted and filled in place (string.h's mint API). */
    char *dst = NULL;
    struct velo_lang_string *r = str_mint(ctx, rlen, &dst);
    if (r == NULL) {
        return false;
    }
    int64_t wrote =
        velo_cgstr_span_replace_fill(dst, sb, slen, ob, olen, wb, wlen, limit);
    assert((size_t)wrote == rlen);
    (void)wrote;
    *out = velo_lang_string_value(r);
    return true;
}

/* `id(x)` — a struct's IDENTITY as an int: which object it is, not what it
 * holds. A VELO_LANG_STRUCT value borrows a pointer to a pool-owned heap
 * object, and that pointer is stable for the object's lifetime (reaching the
 * same node by two paths yields the same value), so it IS the identity.
 *
 * This is what lets a derived graph traversal keep a `Set[int]` of visited
 * nodes. Identity is deliberately NOT `==`: a struct that derives `__eq__`
 * compares STRUCTURALLY, which would conflate two distinct-but-equal nodes and
 * silently truncate the walk.
 *
 * The value is an opaque token, in the spirit of C's pointer-to-integer cast:
 * comparable and hashable, but not an address to do arithmetic on, and it says
 * nothing once the object it named is gone. */
static bool
nat_id(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
       velo_lang_value_t *out)
{
    (void)n;
    /* None is a valid struct-typed value and has no object: it IS the NULL
     * struct pointer (velo_lang_none's zero payload), so the cast gives it
     * 0, the one identity no live struct can have -- no tag read.
     * `uintptr_t` first, matching the C backend's cast exactly, so
     * both backends yield the same int for the same object. */
    *out = velo_lang_int(
        (int64_t)(uintptr_t)velo_lang_native_arg_payload(ctx, a, 0).as.strct);
    return true;
}

/* `hash(x)` — a hashable scalar's 64-bit hash as an int. Dispatches on the
 * arg's STATIC type (de-box A): a str hashes its bytes (velo_hash_bytes),
 * everything else is int-represented (int/bool/char/enum) and hashes its int64.
 * FLOAT never reaches here (the checker rejects it as unhashable), nor does a
 * STRUCT (a struct hashes through its own `x.__hash__()` method), so those are
 * unreachable.
 *
 * The mix is velo_lang_hash_i64 / velo_lang_hash_bytes (int_ops.h) — the SAME
 * functions the C backend emits, so `hash(x)` yields the identical int on both
 * backends (its result is user-visible: `print(hash(5))`, a derived
 * `__hash__`).
 */
static bool
nat_hash(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
         velo_lang_value_t *out)
{
    (void)n;
    velo_lang_type_kind_t k = velo_lang_native_arg_kind(ctx, 0);
    if (k == VELO_LT_STRING || k == VELO_LT_BYTES) {
        /* A bytes hashes its bytes exactly as a str does (design §4.10):
         * hash(b"abc") == hash("abc"), on both backends. */
        *out = velo_lang_int(velo_lang_hash_bytes(
            velo_lang_str_bytes(a[0].as.str), velo_lang_str_len(a[0].as.str)));
    } else {
        /* int/bool/char/enum: all int-represented. A bool reads .as.b, the rest
         * .as.i; normalise a bool to 0/1 first so hash(true) == hash(1). */
        int64_t v = (k == VELO_LT_BOOL) ? (a[0].as.b ? 1 : 0) : a[0].as.i;
        *out = velo_lang_int(velo_lang_hash_i64(v));
    }
    return true;
}

static bool
nat_ord(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
        velo_lang_value_t *out)
{
    (void)n;
    if (velo_lang_str_len(a[0].as.str) != 1) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        nat_fault_text(ctx, VELO_LANG_FAULT_ORD_SINGLE_CHAR);
        return false;
    }
    *out = velo_lang_int((unsigned char)velo_lang_str_bytes(a[0].as.str)[0]);
    return true;
}

static bool
nat_chr(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
        velo_lang_value_t *out)
{
    (void)n;
    /* The row is VELO_NAT_ARG_INT (a float is a compile error),
     * so the argument is an int: read .as.i, as the C backend does. */
    int64_t code = a[0].as.i;
    if (code < 0 || code > 255) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        nat_fault_text(ctx, VELO_LANG_FAULT_CHR_BYTE_RANGE);
        return false;
    }
    char c = (char)code;
    struct velo_lang_string *r = nat_str_dup(ctx, &c, 1);
    if (r == NULL) {
        return false;
    }
    *out = velo_lang_string_value(r);
    return true;
}

/* char(n): a `char` (Unicode scalar value) from a code point. Unlike chr()
 * (byte 0..255 -> 1-byte str), this validates the full scalar-value range and
 * yields a `char` — int-represented, so the value is the code point itself; its
 * static type (char) is what str()/comparison dispatch on. */
static bool
nat_char(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
         velo_lang_value_t *out)
{
    (void)n;
    int64_t code = a[0].as.i; /* INT-only row */
    if (!velo_utf8_is_scalar(code)) {
        ctx->error = VELO_ERROR_LANG_RUNTIME;
        nat_fault_text(ctx, VELO_LANG_FAULT_CHAR_SCALAR);
        return false;
    }
    *out = velo_lang_int(code);
    return true;
}

/* THE STRUCT-INVARIANT FAULT.
 *
 * A breaking mutation is a BUG, not an expected outcome — that is the whole of
 * DEC-4-FAULT, and it is why this is a fault and not a `! RefineError`.
 * CONSTRUCTION can fail on data the program did not choose (a parsed pair, a
 * user's two numbers), so it hands back a value the caller must handle; a
 * WRITE that breaks the invariant is the program contradicting itself, and
 * there is nothing sensible for a caller to do about it. The same split
 * argparse draws between a bad argument and a bad argument SPEC.
 *
 * It reports through the registry's ordinary task-fault channel (false +
 * ctx->error/ctx->msg), so the VM's observable behaviour is an index-out-of-
 * range's: the task dies with the code latched and the message on the error
 * stream. The C backend has a bespoke arm (cname is NULL) that latches the
 * same code — see the emitter. */
static bool
nat_invariant_fault(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)n;
    *out = velo_lang_none();
    ctx->error = VELO_ERROR_REFINE;
    snprintf(ctx->msg, sizeof(ctx->msg), "'%.*s' broke its invariant",
             (int)velo_lang_str_len(a[0].as.str),
             velo_lang_str_bytes(a[0].as.str));
    return false;
}

/* `fault(msg)`: the task faults here, `msg` its message (truncated to the
 * diagnostic buffer, the same bound the C backend's message buffer has). The
 * C backend's arm is bespoke (cname is NULL): velo_cgfault_msg_str. */
static bool
nat_fault(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
          velo_lang_value_t *out)
{
    (void)n;
    *out = velo_lang_none();
    ctx->error = VELO_ERROR_LANG_RUNTIME;
    size_t len = velo_lang_str_len(a[0].as.str);
    int keep = len > sizeof(ctx->msg) ? (int)sizeof(ctx->msg) : (int)len;
    snprintf(ctx->msg, sizeof(ctx->msg), "%.*s", keep,
             velo_lang_str_bytes(a[0].as.str));
    return false;
}

/* `exit(code=0)`: the process ends with `code` after every task's cleanup. The
 * calling task unwinds as for a fault (VELO_ERROR_LANG_EXIT, which reports
 * nothing); the C backend's arm is bespoke (cname is NULL): velo_cgexit. */
static bool
nat_exit(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a, size_t n,
         velo_lang_value_t *out)
{
    *out = velo_lang_none();
    velo_stop_signal_request_exit(n > 0 ? (int)(a[0].as.i & 0xff) : 0);
    ctx->error = VELO_ERROR_LANG_EXIT;
    ctx->msg[0] = '\0';
    return false;
}

/* The logging, velo, bits and datetime natives. */
#include "velo/lang/native_modules.inc"

/* The registry. Order is irrelevant (looked up by name); the compiled index is
 * stable for one build. */
/* Every PARKING row's `fn`. A parking row is reached through
 * VELO_OP_TLS_STEP on the VM and through an emitted state machine natively --
 * never through VELO_OP_CALL_NATIVE, because a native `fn` returns a VALUE and
 * a park has to return an OUTCOME (velo_nat_park_t's own doc carries the full
 * argument). NULL would be the honest spelling of "never called", and it is the
 * wrong one: the CALL_NATIVE path dereferences `fn` unconditionally, so a
 * compiler arm that ever stopped recognising one of these rows would crash
 * instead of complaining. This complains. */
static bool
nat_parking_unreachable(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)a;
    (void)n;
    (void)out;
    ctx->error = VELO_ERROR_LANG_RUNTIME;
    snprintf(ctx->msg, sizeof(ctx->msg),
             "internal: a parking builtin was called through the registry");
    return false;
}

static const velo_lang_native_t g_natives[] = {
    {"len", 1, 1, VELO_NAT_ARG_LEN, VELO_NAT_RET_INT, nat_len, .pure = true,
     .pure_unless_dunder = "__len__", .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    /* File input: read/readline/lines are IO_READ* opcodes, not natives;
     * open parks at a site (`.offload`), close/stdin are ordinary natives. */
    {"open", 1, 3, VELO_NAT_ARG_STRING, VELO_NAT_RET_FILE_EU, nat_open,
     .offload = &g_nat_open_offload, .uses = VELO_NAT_USES_FS,
     .touches = VELO_NAT_TOUCHES_IO},
    {"close", 1, 1, VELO_NAT_ARG_CLOSE, VELO_NAT_RET_NONE, nat_close,
     .uses = VELO_NAT_USES_FS | VELO_NAT_USES_NET,
     .touches = VELO_NAT_TOUCHES_IO},
    {"stdin", 0, 0, VELO_NAT_ARG_ANY, VELO_NAT_RET_FILE, nat_stdin,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_IO},
    {"stdout", 0, 0, VELO_NAT_ARG_ANY, VELO_NAT_RET_FILE, nat_stdout,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_IO},
    {"stderr", 0, 0, VELO_NAT_ARG_ANY, VELO_NAT_RET_FILE, nat_stderr,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_IO},
    {"set_stdin", 1, 1, VELO_NAT_ARG_FILE, VELO_NAT_RET_NONE, nat_set_stdin,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_IO},
    {"set_stdout", 1, 1, VELO_NAT_ARG_FILE, VELO_NAT_RET_NONE, nat_set_stdout,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_IO},
    {"set_stderr", 1, 1, VELO_NAT_ARG_FILE, VELO_NAT_RET_NONE, nat_set_stderr,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_IO},
    {"pipe", 0, 0, VELO_NAT_ARG_ANY, VELO_NAT_RET_FILE, nat_pipe,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_IO},
    {"pipe_writer", 1, 1, VELO_NAT_ARG_FILE, VELO_NAT_RET_FILE, nat_pipe_writer,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_IO},
    /* AF_UNIX sockets.
     * listen is a synchronous native; accept/connect/sock_recv/sock_send
     * park, so they compile to dedicated opcodes instead (sock_send to the
     * framed SOCK_WRITE). */
    /* listen(path)/listen(port)/listen(host, port). Overloaded,
     * so arg-typed by the checker's special form (arg_kind is ANY here). */
    {"listen", 1, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_SOCKET_EU, nat_listen,
     .uses = VELO_NAT_USES_NET, .touches = VELO_NAT_TOUCHES_IO},
    {"listen_shared", 1, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_SOCKET_EU,
     nat_listen_shared, .uses = VELO_NAT_USES_NET,
     .touches = VELO_NAT_TOUCHES_IO},
    {"subprocess_socket", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_SOCKET_EU,
     nat_subprocess_socket, .uses = VELO_NAT_USES_PROC,
     .touches = VELO_NAT_TOUCHES_IO},
    /* sock_send(s, msg) -> None: the row types the call; every call is the
     * framed VELO_OP_SOCK_WRITE, so this body is not reached from a
     * program. */
    {"sock_send", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_NONE, nat_sock_send,
     .uses = VELO_NAT_USES_NET, .touches = VELO_NAT_TOUCHES_IO},
    /* sock_write(s, data) -> int ! IoError: raw, unframed. The row types
     * the call; the VM compiler lowers every sock_write to the parking
     * VELO_OP_SOCK_WRITE, so this body is not reached from a program. */
    {"sock_write", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_INT_EU_IO,
     nat_sock_write, .uses = VELO_NAT_USES_NET, .touches = VELO_NAT_TOUCHES_IO},
    /* sock_write_bytes(s, data: bytes) -> int ! IoError (DEC-B-7): the
     * byte-typed twin, the SAME body (nat_sock_write_as, which writes the
     * (bytes, len) pair and never looks at a NUL) under a thin row of its own
     * so its faults name `sock_write_bytes`, and a `bytes` is the same object
     * as a str at run time. Every call is the dedicated VELO_OP_SOCK_WRITE,
     * shared with `sock_write`. The
     * checker's special form types the argument as `bytes` (the str twin's arm,
     * parameterised on the name), so the row's ANY never admits a str here. */
    {"sock_write_bytes", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_INT_EU_IO,
     nat_sock_write_bytes, .uses = VELO_NAT_USES_NET,
     .touches = VELO_NAT_TOUCHES_IO},
    /* sock_port(s) -> int: infallible, faults on a closed
     * Socket. */
    {"sock_port", 1, 1, VELO_NAT_ARG_ANY, VELO_NAT_RET_INT, nat_sock_port,
     .uses = VELO_NAT_USES_NET, .touches = VELO_NAT_TOUCHES_IO},
    /* sock_peer(s) -> str: infallible, faults on a closed Socket. */
    {"sock_peer", 1, 1, VELO_NAT_ARG_ANY, VELO_NAT_RET_STR, nat_sock_peer,
     .uses = VELO_NAT_USES_NET, .touches = VELO_NAT_TOUCHES_IO},
    /* sock_shutdown_write(s) -> int: infallible, faults on a
     * closed Socket; a failed shutdown() on an open one is a plain -1 (see
     * nat_sock_shutdown_write's own doc comment for why). */
    {"sock_shutdown_write", 1, 1, VELO_NAT_ARG_ANY, VELO_NAT_RET_INT,
     nat_sock_shutdown_write, .uses = VELO_NAT_USES_NET,
     .touches = VELO_NAT_TOUCHES_IO},
    /* --- the `tls` module's PARKING rows ---------------
     *
     * MODULE-SCOPED like `bits`/`debug`, so none of these four is a bare
     * builtin: each is reached only through a `@native` declaration in
     * `stdlib/tls.velo`, and the ordinary import rule then scopes it. That is
     * what lets them keep short names without claiming `read`/`write`/`accept`
     * globally, and a bare `read` could not safely be either way.
     *
     * The C backend resolves every call against the DECLARATION's row
     * (codegen_classify.c's tls_park_kind_of / tls_park_kind_of_resolved),
     * never the callee's own NAME (so a `@native` declaration bound to one
     * of these rows under any name OTHER than the five below, e.g. `task
     * my_read(...)` bound to `name="read_tls"`, resolves like the row
     * `read_tls_bytes` already shares). The `_tls` SUFFIX on each row's name
     * is not load-bearing for recognition; it is the convention
     * that keeps these off the bare-builtin namespace.
     *
     * `fn` is the loud refusal above and `cname` is NULL: both backends emit
     * bespoke arms (velo_nat_park_t). `cheader` is still carried and is the C
     * BACKEND's header rather than the VM's: the generated C needs the fixed
     * codegen glue (velo/lang/cgtls.h, which pulls tlslang.h and the shim
     * itself), and the declaration scan that turns `cheader` into an `#include`
     * is the only reader of this field. The VM's own C is reached through `fn`
     * and the opcode, which need no header of the program's.
     *
     * The argument and return kinds are PARK on all four: one shared
     * constraint could not describe a (handle, Socket) pair and a
     * (handle, int) pair at once, so check_native_task validates these against
     * the park kind instead (typecheck.c's check_native_park_signature). */
    {"accept_tls", 2, 2, VELO_NAT_ARG_PARK, VELO_NAT_RET_PARK,
     nat_parking_unreachable, "tls", NULL, "velo/lang/cgtls.h",
     VELO_NAT_PARK_TLS_ACCEPT, .uses = VELO_NAT_USES_NET,
     .touches = VELO_NAT_TOUCHES_TLS},
    {"connect_tls", 3, 3, VELO_NAT_ARG_PARK, VELO_NAT_RET_PARK,
     nat_parking_unreachable, "tls", NULL, "velo/lang/cgtls.h",
     VELO_NAT_PARK_TLS_CONNECT, .uses = VELO_NAT_USES_NET,
     .touches = VELO_NAT_TOUCHES_TLS},
    {"handshake_tls", 1, 1, VELO_NAT_ARG_PARK, VELO_NAT_RET_PARK,
     nat_parking_unreachable, "tls", NULL, "velo/lang/cgtls.h",
     VELO_NAT_PARK_TLS_HANDSHAKE, .uses = VELO_NAT_USES_NET,
     .touches = VELO_NAT_TOUCHES_TLS},
    {"read_tls", 2, 2, VELO_NAT_ARG_PARK, VELO_NAT_RET_PARK,
     nat_parking_unreachable, "tls", NULL, "velo/lang/cgtls.h",
     VELO_NAT_PARK_TLS_READ, .uses = VELO_NAT_USES_NET,
     .touches = VELO_NAT_TOUCHES_TLS},
    {"write_tls", 2, 2, VELO_NAT_ARG_PARK, VELO_NAT_RET_PARK,
     nat_parking_unreachable, "tls", NULL, "velo/lang/cgtls.h",
     VELO_NAT_PARK_TLS_WRITE, .uses = VELO_NAT_USES_NET,
     .touches = VELO_NAT_TOUCHES_TLS},
    /* append is arg-checked specially (list + element type) in the checker. */
    {"append", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_NONE, nat_append,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    /* add is arg-checked specially (set + element type) in the checker. */
    {"add", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_NONE, nat_add,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"remove", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_NONE, nat_set_remove,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"insert", 3, 3, VELO_NAT_ARG_ANY, VELO_NAT_RET_NONE, nat_insert,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"reverse", 1, 1, VELO_NAT_ARG_ANY, VELO_NAT_RET_NONE, nat_list_reverse,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"clear", 1, 1, VELO_NAT_ARG_ANY, VELO_NAT_RET_NONE, nat_clear,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"discard", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_NONE, nat_set_discard,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"sort", 1, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_NONE, nat_list_sort,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {VELO_NAT_LIST_REPEAT_IN, 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_NONE,
     nat_list_repeat_in, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {VELO_NAT_LIST_INDEX, 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_INT,
     nat_list_index, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {VELO_NAT_LIST_COUNT, 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_INT,
     nat_list_count, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {VELO_NAT_LIST_REMOVE, 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_NONE,
     nat_list_remove, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"extend", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_NONE, nat_extend,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"union", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_RECV, nat_set_union,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"intersection", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_RECV,
     nat_set_intersection, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"difference", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_RECV,
     nat_set_difference, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"symmetric_difference", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_RECV,
     nat_set_symmetric_difference, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"update", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_NONE, nat_set_update,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"intersection_update", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_NONE,
     nat_set_intersection_update, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"difference_update", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_NONE,
     nat_set_difference_update, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"symmetric_difference_update", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_NONE,
     nat_set_symmetric_difference_update, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"issubset", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_BOOL, nat_set_issubset,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"issuperset", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_BOOL,
     nat_set_issuperset, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"isdisjoint", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_BOOL,
     nat_set_isdisjoint, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    /* sum is arg-checked specially (iterable + element type, the start the
     * checker supplies) in the checker. */
    {"sum", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_SAME_NUM, nat_sum,
     .pure = true, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"str", 1, 1, VELO_NAT_ARG_STRABLE, VELO_NAT_RET_STR, nat_str, .pure = true,
     .pure_unless_dunder = "__str__", .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    /* format(value, spec) -> str. cname is NULL: the
     * VALUE argument is polymorphic (int/float/str), so — like str/int/float
     * above — the C backend bespoke-emits one of three helpers keyed on the
     * arg's static type (VELO_AST_CALL_BUILTIN_FORMAT in codegen.c) rather
     * than calling one fixed C function through this row. */
    {"format", 2, 2, VELO_NAT_ARG_FORMAT_SPEC, VELO_NAT_RET_STR, nat_format,
     .pure = true, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"int", 1, 2, VELO_NAT_ARG_SCALAR, VELO_NAT_RET_INT_EU_STR, nat_int,
     .pure = true, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"float", 1, 1, VELO_NAT_ARG_SCALAR, VELO_NAT_RET_FLOAT_EU_STR, nat_float,
     .pure = true, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"abs", 1, 1, VELO_NAT_ARG_NUMBER, VELO_NAT_RET_SAME_NUM, nat_abs,
     .pure = true, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
/* The `path` module's rows (VELO_NATIVE_PATH_ROWS). */
#define NAT_PATH_ROW(name, lo, hi, arg, ret, use, touch)                       \
    {#name,                                                                    \
     lo,                                                                       \
     hi,                                                                       \
     VELO_NAT_ARG_##arg,                                                       \
     VELO_NAT_RET_##ret,                                                       \
     nat_path_##name,                                                          \
     "path",                                                                   \
     "velo_pathlang_" #name,                                                   \
     "velo/lang/pathlang.h",                                                   \
     .uses = (use),                                                            \
     .touches = VELO_NAT_TOUCHES_##touch},
    VELO_NATIVE_PATH_ROWS(NAT_PATH_ROW)
#undef NAT_PATH_ROW
    /* The `velo.core` module's DEFERRED-gate pair: a bool in, and a
     * bool out — the C API in velo/scheduler.h, one core both backends
     * call. */
    {"set_deferred_enabled", 1, 1, VELO_NAT_ARG_BOOL, VELO_NAT_RET_NONE,
     nat_deferred_set, "velo.core", "velo_priority_set_deferred_enabled",
     "velo/scheduler.h", .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_STATE},
    {"deferred_enabled", 0, 0, VELO_NAT_ARG_ANY, VELO_NAT_RET_BOOL,
     nat_deferred_get, "velo.core", "velo_priority_deferred_enabled",
     "velo/scheduler.h", .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_STATE},
    /* The `velo.core` module's NUMERICAL-GUARD pair: the same
     * bool-in/bool-out shape over velo/lang/trap.h. The C symbols are
     * `static inline` in that header rather than out-of-line functions — the
     * emitted C includes it and calls them exactly as it would a linked
     * symbol, and the store path reads the flag without a call. */
    {"set_trap_numeric_enabled", 1, 1, VELO_NAT_ARG_BOOL, VELO_NAT_RET_NONE,
     nat_trap_numeric_set, "velo.core", "velo_lang_set_trap_numeric_enabled",
     "velo/lang/trap.h", .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_STATE},
    {"trap_numeric_enabled", 0, 0, VELO_NAT_ARG_ANY, VELO_NAT_RET_BOOL,
     nat_trap_numeric_get, "velo.core", "velo_lang_trap_numeric_enabled",
     "velo/lang/trap.h", .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_STATE},
    /* The `velo.core` module's VERSION accessor: the only
     * row in the table whose cname returns a `str`, which is why it needs a
     * shim (velolang.h) where the gate pairs above name their C API directly.
     * Bare `version()`, no setter — R7 asks for a pair only where one is
     * settable, and the runtime's version is a constant. */
    {"version", 0, 0, VELO_NAT_ARG_ANY, VELO_NAT_RET_STR, nat_velo_version,
     "velo.core", "velo_velolang_version", "velo/lang/velolang.h",
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
/* The `debug` module's rows (VELO_NATIVE_DEBUG_ROWS). */
#define NAT_DEBUG_ROW(name, lo, hi, arg, ret, use, touch)                      \
    {#name,                                                                    \
     lo,                                                                       \
     hi,                                                                       \
     VELO_NAT_ARG_##arg,                                                       \
     VELO_NAT_RET_##ret,                                                       \
     nat_debug_##name,                                                         \
     "debug",                                                                  \
     "velo_debuglang_" #name,                                                  \
     "velo/lang/debuglang.h",                                                  \
     .uses = VELO_NAT_USES_##use,                                              \
     .touches = VELO_NAT_TOUCHES_##touch},
    VELO_NATIVE_DEBUG_ROWS(NAT_DEBUG_ROW)
#undef NAT_DEBUG_ROW
    /* `bits` module natives: name, arity, arg/ret kinds, the
     * VM's fn, then MODULE, the C symbol the code generator calls, and the
     * header that declares it. ARG_INT rather than ARG_NUMBER throughout: these
     * C functions read an integer, and NUMBER would admit a float whose bit
     * pattern the VM reads while the emitted C converts its value. */
    {"popcount", 1, 1, VELO_NAT_ARG_INT, VELO_NAT_RET_INT, nat_bits_popcount,
     "bits", "velo_bitlang_popcount", "velo/lang/bitlang.h",
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    /* `logging` module: one C channel both backends call. */
    {"enabled", 1, 1, VELO_NAT_ARG_INT, VELO_NAT_RET_BOOL, nat_logging_enabled,
     "logging", "velo_logginglang_enabled", "velo/lang/logginglang.h",
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_IO},
    {"record", 3, 3, VELO_NAT_ARG_INT_THEN_STRING, VELO_NAT_RET_NONE,
     nat_logging_record, "logging", "velo_logginglang_record",
     "velo/lang/logginglang.h", .uses = VELO_NAT_USES_FS | VELO_NAT_USES_CLOCK,
     .touches = VELO_NAT_TOUCHES_IO | VELO_NAT_TOUCHES_CLOCK},
    {"enabled_for", 2, 2, VELO_NAT_ARG_INT_THEN_STRING, VELO_NAT_RET_BOOL,
     nat_logging_enabled_for, "logging", "velo_logginglang_enabled_for",
     "velo/lang/logginglang.h", .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_IO},
    {"set_level", 2, 2, VELO_NAT_ARG_INT_THEN_STRING, VELO_NAT_RET_NONE,
     nat_logging_set_level, "logging", "velo_logginglang_set_level",
     "velo/lang/logginglang.h", .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_IO},
    {"level", 1, 1, VELO_NAT_ARG_STRING, VELO_NAT_RET_INT, nat_logging_level,
     "logging", "velo_logginglang_level", "velo/lang/logginglang.h",
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_IO},
    {"configure", 6, 6, VELO_NAT_ARG_INT_THEN_STRING, VELO_NAT_RET_STR,
     nat_logging_configure, "logging", "velo_logginglang_configure",
     "velo/lang/logginglang.h", .uses = VELO_NAT_USES_FS, .int_args = 1u << 5,
     .touches = VELO_NAT_TOUCHES_IO},
    {"configure_force", 6, 6, VELO_NAT_ARG_INT_THEN_STRING, VELO_NAT_RET_STR,
     nat_logging_configure_force, "logging", "velo_logginglang_configure_force",
     "velo/lang/logginglang.h", .uses = VELO_NAT_USES_FS, .int_args = 1u << 5,
     .touches = VELO_NAT_TOUCHES_IO},
    /* `emit` module (GI 7a): the Emit drop contract's observable half —
     * both backends read the ONE core aggregate, so parity cannot
     * disagree (the shared-C-core posture the bits module records). */
    {"dropped", 0, 0, VELO_NAT_ARG_INT, VELO_NAT_RET_INT, nat_emit_dropped,
     "emit", "velo_chan_host_emit_dropped_i64", "velo/chan_host.h",
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_STATE},
    /* `signals` module: a signal to a Chan[int] (velo/stop_signal.h, one core
     * both backends call); int_args bit 1: the signal's number. */
    {"catch", 2, 2, VELO_NAT_ARG_CHAN_INT, VELO_NAT_RET_BOOL,
     nat_signals_listen, "signals", "velo_stop_signal_listen",
     "velo/stop_signal.h", .int_args = 1u << 1, .uses = VELO_NAT_USES_PROC,
     .touches = VELO_NAT_TOUCHES_IO},
    {"release", 2, 2, VELO_NAT_ARG_CHAN_INT, VELO_NAT_RET_NONE,
     nat_signals_unlisten, "signals", "velo_stop_signal_unlisten",
     "velo/stop_signal.h", .int_args = 1u << 1, .uses = VELO_NAT_USES_PROC,
     .touches = VELO_NAT_TOUCHES_IO},
    {"clz", 1, 1, VELO_NAT_ARG_INT, VELO_NAT_RET_INT, nat_bits_clz, "bits",
     "velo_bitlang_clz", "velo/lang/bitlang.h", .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"ctz", 1, 1, VELO_NAT_ARG_INT, VELO_NAT_RET_INT, nat_bits_ctz, "bits",
     "velo_bitlang_ctz", "velo/lang/bitlang.h", .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"ffs", 1, 1, VELO_NAT_ARG_INT, VELO_NAT_RET_INT, nat_bits_ffs, "bits",
     "velo_bitlang_ffs", "velo/lang/bitlang.h", .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"parity", 1, 1, VELO_NAT_ARG_INT, VELO_NAT_RET_INT, nat_bits_parity,
     "bits", "velo_bitlang_parity", "velo/lang/bitlang.h",
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"bit_reverse", 1, 1, VELO_NAT_ARG_INT, VELO_NAT_RET_INT,
     nat_bits_bit_reverse, "bits", "velo_bitlang_reverse",
     "velo/lang/bitlang.h", .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"bswap32", 1, 1, VELO_NAT_ARG_INT, VELO_NAT_RET_INT, nat_bits_bswap32,
     "bits", "velo_bitlang_bswap32", "velo/lang/bitlang.h",
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"bswap64", 1, 1, VELO_NAT_ARG_INT, VELO_NAT_RET_INT, nat_bits_bswap64,
     "bits", "velo_bitlang_bswap64", "velo/lang/bitlang.h",
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"rotl", 2, 2, VELO_NAT_ARG_INT, VELO_NAT_RET_INT, nat_bits_rotl, "bits",
     "velo_bitlang_rotl", "velo/lang/bitlang.h", .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"rotr", 2, 2, VELO_NAT_ARG_INT, VELO_NAT_RET_INT, nat_bits_rotr, "bits",
     "velo_bitlang_rotr", "velo/lang/bitlang.h", .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    /* `datetime` module's one native: the real-time
     * clock, module-scoped exactly like the `bits` rows above -- see
     * nat_datetime_realtime_ns's own doc comment for why this moved off
     * `@extern`. Zero args, so ARG_INT (like `targets_count`'s own 0-arg
     * row above) is a don't-care. */
    {"realtime_ns", 0, 0, VELO_NAT_ARG_INT, VELO_NAT_RET_INT,
     nat_datetime_realtime_ns, "datetime", "velo_clock_realtime_ns",
     "velo/timer.h", .uses = VELO_NAT_USES_CLOCK,
     .touches = VELO_NAT_TOUCHES_CLOCK},
/* The `math` module's libm rows (VELO_NATIVE_MATH_ROWS). */
#define NAT_MATH_ROW(fn, arity)                                                \
    {#fn,                                                                      \
     arity,                                                                    \
     arity,                                                                    \
     VELO_NAT_ARG_NUMBER,                                                      \
     VELO_NAT_RET_FLOAT,                                                       \
     nat_math_##fn,                                                            \
     "math",                                                                   \
     #fn,                                                                      \
     "math.h",                                                                 \
     .lib = "m",                                                               \
     .uses = VELO_NAT_USES_NONE,                                               \
     .touches = VELO_NAT_TOUCHES_NONE},
    VELO_NATIVE_MATH_ROWS(NAT_MATH_ROW)
#undef NAT_MATH_ROW
    /* libm's lgamma writes the process-global signgam: both backends call
     * the reentrant one in velo/lang/mathlang.h. */
    {"lgamma", 1, 1, VELO_NAT_ARG_NUMBER, VELO_NAT_RET_FLOAT, nat_math_lgamma,
     "math", "velo_mathlang_lgamma", "velo/lang/mathlang.h", .lib = "m",
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    /* The `secrets` module's one row: the OS entropy draw. */
    {"os_random", 0, 0, VELO_NAT_ARG_INT, VELO_NAT_RET_INT,
     nat_secrets_os_random, "secrets", "velo_os_random_u64", "velo/csprng.h",
     .uses = VELO_NAT_USES_ENTROPY, .touches = VELO_NAT_TOUCHES_IO},
    /* The `sys` module's rows: the program's arguments, environment and run
     * profile. */
    {"argc", 0, 0, VELO_NAT_ARG_INT, VELO_NAT_RET_INT, nat_sys_argc, "sys",
     "velo_os_argc", "velo/os_env.h", .uses = VELO_NAT_USES_ENV,
     .touches = VELO_NAT_TOUCHES_IO},
    {"argv", 1, 1, VELO_NAT_ARG_INT, VELO_NAT_RET_STR, nat_sys_argv, "sys",
     "velo_syslang_argv", "velo/lang/syslang.h", .uses = VELO_NAT_USES_ENV,
     .touches = VELO_NAT_TOUCHES_IO},
    {"has_library", 1, 1, VELO_NAT_ARG_STRING, VELO_NAT_RET_BOOL,
     nat_sys_has_library, "sys", "velo_syslang_has_library",
     "velo/lang/syslang.h", .uses = VELO_NAT_USES_FS,
     .touches = VELO_NAT_TOUCHES_IO},
    {"profile", 0, 0, VELO_NAT_ARG_ANY, VELO_NAT_RET_STR, nat_sys_profile,
     "sys", "velo_syslang_profile", "velo/lang/syslang.h",
     .uses = VELO_NAT_USES_ENV, .touches = VELO_NAT_TOUCHES_IO},
    VELO_NATIVE_SUBPROCESS_ROWS(VELO_NATIVE_SUBPROCESS_TABLE_ROW)
        VELO_NATIVE_OS_ROWS(VELO_NATIVE_OS_TABLE_ROW)
            VELO_NATIVE_SIM_ROWS(VELO_NATIVE_SIM_TABLE_ROW)
    /* `datetime`'s named zones: a str zone, then an int instant (int_args
     * bit 1: the checker holds the second parameter to int). */
    {"tz_offset", 2, 2, VELO_NAT_ARG_STRING, VELO_NAT_RET_INT,
     nat_datetime_tz_offset, "datetime", "velo_tzlang_offset",
     "velo/lang/tzlang.h", .int_args = 1u << 1, .uses = VELO_NAT_USES_FS,
     .touches = VELO_NAT_TOUCHES_IO},
    {"tz_abbr", 2, 2, VELO_NAT_ARG_STRING, VELO_NAT_RET_STR,
     nat_datetime_tz_abbr, "datetime", "velo_tzlang_abbr", "velo/lang/tzlang.h",
     .int_args = 2, .uses = VELO_NAT_USES_FS, .touches = VELO_NAT_TOUCHES_IO},
    /* The `fs` module's handle rows (VELO_NATIVE_FS_ROWS). */
    VELO_NATIVE_FS_ROWS(VELO_NATIVE_FS_TABLE_ROW)
    /* The bytes <-> Array conversions (native_bytesconv.c): each typed by
     * its call's own checker arm and lowered by a bespoke arm per backend
     * (a NULL cname). `read_into` is the `fs` declaration's row; the two
     * Array ones sit in a module no source can import, so only the
     * compiler reaches them. */
    {"read_into", 3, 3, VELO_NAT_ARG_FILE_INT_ARRAY, VELO_NAT_RET_INT_EU_IO,
     nat_fs_read_into, "fs", NULL, "velo/lang/fslang.h",
     .uses = VELO_NAT_USES_FS, .touches = VELO_NAT_TOUCHES_IO},
    {"to_le_bytes", 1, 1, VELO_NAT_ARG_ARRAY, VELO_NAT_RET_STR,
     nat_array_to_le_bytes, VELO_NATIVE_ARRAY_MODULE, NULL, NULL,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"from_le_bytes", 2, 2, VELO_NAT_ARG_ARRAY, VELO_NAT_RET_ARRAY,
     nat_array_from_le_bytes, VELO_NATIVE_ARRAY_MODULE, NULL, NULL,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    /* The `regex` module's rows (VELO_NATIVE_REGEX_ROWS). */
    VELO_NATIVE_REGEX_ROWS(VELO_NATIVE_REGEX_TABLE_ROW)
    /* The `csv` module's record scanner (VELO_NATIVE_CSV_ROWS). */
    VELO_NATIVE_CSV_ROWS(VELO_NATIVE_CSV_TABLE_ROW)
    /* The `zlib` module's rows (VELO_NATIVE_ZLIB_ROWS). */
    VELO_NATIVE_ZLIB_ROWS(VELO_NATIVE_ZLIB_TABLE_ROW)
    /* The `sodium` module's rows (VELO_NATIVE_SODIUM_ROWS). */
    VELO_NATIVE_SODIUM_ROWS(VELO_NATIVE_SODIUM_TABLE_ROW)
    /* Its Argon2 rows (VELO_NATIVE_SODIUM_PARK_ROWS). */
    VELO_NATIVE_SODIUM_PARK_ROWS(VELO_NATIVE_SODIUM_PARK_TABLE_ROW)
    /* The `secrets` module's declared rows (VELO_NATIVE_SECRETS_ROWS). */
    VELO_NATIVE_SECRETS_ROWS(VELO_NATIVE_SECRETS_TABLE_ROW)
    /* The `hashlib` module's rows (VELO_NATIVE_HASHLIB_ROWS). */
    VELO_NATIVE_HASHLIB_ROWS(VELO_NATIVE_HASHLIB_TABLE_ROW)
    /* The `gzip` module's raw text of a stream's bytes. */
    {"raw_text", 1, 1, VELO_NAT_ARG_DECLARED, VELO_NAT_RET_STR,
     nat_gzip_raw_text, "gzip", "velo_zliblang_raw_text",
     "velo/lang/zliblang.h", .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE, .decl_args = "y"},
    /* The same, for `httpclient`'s decoded reply body. */
    {"raw_text", 1, 1, VELO_NAT_ARG_DECLARED, VELO_NAT_RET_STR,
     nat_gzip_raw_text, "httpclient", "velo_zliblang_raw_text",
     "velo/lang/zliblang.h", .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE, .decl_args = "y"},
    /* The `image` module's rows (VELO_NATIVE_IMAGE_ROWS). */
    VELO_NATIVE_IMAGE_ROWS(VELO_NATIVE_IMAGE_TABLE_ROW)
    /* `datetime.monotonic_ns`: the monotonic clock, same shape. */
    {"monotonic_ns", 0, 0, VELO_NAT_ARG_INT, VELO_NAT_RET_INT,
     nat_datetime_monotonic_ns, "datetime", "velo_clock_now_ns", "velo/timer.h",
     .uses = VELO_NAT_USES_CLOCK, .touches = VELO_NAT_TOUCHES_CLOCK},
    /* min/max cap at the shared arg limit so both backends agree. */
    {"min", 1, VELO_LANG_MAX_ARGS, VELO_NAT_ARG_NUMBER, VELO_NAT_RET_SAME_NUM,
     nat_min, .pure = true, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"max", 1, VELO_LANG_MAX_ARGS, VELO_NAT_ARG_NUMBER, VELO_NAT_RET_SAME_NUM,
     nat_max, .pure = true, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"round", 1, 2, VELO_NAT_ARG_NUMBER, VELO_NAT_RET_INT, nat_round,
     .pure = true, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"upper", 1, 1, VELO_NAT_ARG_STRING, VELO_NAT_RET_STR, nat_upper,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"lower", 1, 1, VELO_NAT_ARG_STRING, VELO_NAT_RET_STR, nat_lower,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"strip", 1, 2, VELO_NAT_ARG_STRING, VELO_NAT_RET_STR, nat_strip,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"lstrip", 1, 2, VELO_NAT_ARG_STRING, VELO_NAT_RET_STR, nat_lstrip,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"rstrip", 1, 2, VELO_NAT_ARG_STRING, VELO_NAT_RET_STR, nat_rstrip,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"removeprefix", 2, 2, VELO_NAT_ARG_STRING, VELO_NAT_RET_STR,
     nat_removeprefix, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"removesuffix", 2, 2, VELO_NAT_ARG_STRING, VELO_NAT_RET_STR,
     nat_removesuffix, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"title", 1, 1, VELO_NAT_ARG_STRING, VELO_NAT_RET_STR, nat_title,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"capitalize", 1, 1, VELO_NAT_ARG_STRING, VELO_NAT_RET_STR, nat_capitalize,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"swapcase", 1, 1, VELO_NAT_ARG_STRING, VELO_NAT_RET_STR, nat_swapcase,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"islower", 1, 1, VELO_NAT_ARG_STRING, VELO_NAT_RET_BOOL, nat_islower,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"isupper", 1, 1, VELO_NAT_ARG_STRING, VELO_NAT_RET_BOOL, nat_isupper,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"find", 2, 3, VELO_NAT_ARG_STRING, VELO_NAT_RET_INT, nat_find,
     .int_args = 1u << 2, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"rfind", 2, 2, VELO_NAT_ARG_STRING, VELO_NAT_RET_INT, nat_rfind,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"count", 2, 2, VELO_NAT_ARG_STRING, VELO_NAT_RET_INT, nat_count,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"index", 2, 2, VELO_NAT_ARG_STRING, VELO_NAT_RET_INT, nat_index,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"rindex", 2, 2, VELO_NAT_ARG_STRING, VELO_NAT_RET_INT, nat_rindex,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"contains", 2, 2, VELO_NAT_ARG_STRING, VELO_NAT_RET_BOOL, nat_contains,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"join", 2, 2, VELO_NAT_ARG_ANY, VELO_NAT_RET_STR, nat_join,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"replace", 3, 4, VELO_NAT_ARG_STRING, VELO_NAT_RET_STR, nat_replace,
     .int_args = 1u << 3, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"ljust", 2, 3, VELO_NAT_ARG_STRING, VELO_NAT_RET_STR, nat_ljust,
     .int_args = 1u << 1, .char_args = 1u << 2, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"rjust", 2, 3, VELO_NAT_ARG_STRING, VELO_NAT_RET_STR, nat_rjust,
     .int_args = 1u << 1, .char_args = 1u << 2, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"center", 2, 3, VELO_NAT_ARG_STRING, VELO_NAT_RET_STR, nat_center,
     .int_args = 1u << 1, .char_args = 1u << 2, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"zfill", 2, 2, VELO_NAT_ARG_STRING, VELO_NAT_RET_STR, nat_zfill,
     .int_args = 1u << 1, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"startswith", 2, 2, VELO_NAT_ARG_STRING, VELO_NAT_RET_BOOL, nat_startswith,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"endswith", 2, 2, VELO_NAT_ARG_STRING, VELO_NAT_RET_BOOL, nat_endswith,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"isdigit", 1, 1, VELO_NAT_ARG_STR_OR_CHAR, VELO_NAT_RET_BOOL, nat_isdigit,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"isalpha", 1, 1, VELO_NAT_ARG_STR_OR_CHAR, VELO_NAT_RET_BOOL, nat_isalpha,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"isalnum", 1, 1, VELO_NAT_ARG_STR_OR_CHAR, VELO_NAT_RET_BOOL, nat_isalnum,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"isspace", 1, 1, VELO_NAT_ARG_STR_OR_CHAR, VELO_NAT_RET_BOOL, nat_isspace,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"id", 1, 1, VELO_NAT_ARG_STRUCT, VELO_NAT_RET_INT, nat_id,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE,
     .address = true},
    {VELO_LANG_NATIVE_IDENTITY, 1, 1, VELO_NAT_ARG_STRUCT, VELO_NAT_RET_INT,
     nat_id, .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"hash", 1, 1, VELO_NAT_ARG_HASHABLE, VELO_NAT_RET_INT, nat_hash,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"ord", 1, 1, VELO_NAT_ARG_STRING, VELO_NAT_RET_INT, nat_ord, .pure = true,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"chr", 1, 1, VELO_NAT_ARG_INT, VELO_NAT_RET_STR, nat_chr, .pure = true,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"char", 1, 1, VELO_NAT_ARG_INT, VELO_NAT_RET_CHAR, nat_char, .pure = true,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    /* The struct-invariant fault. GLOBAL rather than
     * module-scoped because the checker splices calls of it into any module's
     * code and there is no import to hang it on — safe precisely because its
     * name carries the internal joint and cannot be lexed from source. */
    {VELO_LANG_NATIVE_INVARIANT_FAULT, 1, 1, VELO_NAT_ARG_STRING,
     VELO_NAT_RET_NONE, nat_invariant_fault, .uses = VELO_NAT_USES_NONE,
     .touches = VELO_NAT_TOUCHES_NONE},
    {"fault", 1, 1, VELO_NAT_ARG_STRING, VELO_NAT_RET_NONE, nat_fault,
     .uses = VELO_NAT_USES_NONE, .touches = VELO_NAT_TOUCHES_NONE},
    {"exit", 0, 1, VELO_NAT_ARG_INT, VELO_NAT_RET_NONE, nat_exit,
     .uses = VELO_NAT_USES_PROC, .touches = VELO_NAT_TOUCHES_IO},
};
#define VELO_NATIVE_COUNT (sizeof(g_natives) / sizeof(g_natives[0]))
_Static_assert(VELO_NATIVE_COUNT <= VELO_NATIVE_INDEX_LIMIT,
               "VELO_OP_CALL_NATIVE packs the row index in 10 bits");

int
velo_lang_native_find(const char *name, size_t len)
{
    for (size_t i = 0; i < VELO_NATIVE_COUNT; i++) {
        /* A module-scoped row is not a bare builtin: skipping it here is what
         * keeps `popcount(x)` an ordinary undefined name until `bits` is
         * imported, rather than a global the language silently grew. */
        if (g_natives[i].module == NULL && strlen(g_natives[i].name) == len &&
            memcmp(g_natives[i].name, name, len) == 0) {
            return (int)i;
        }
    }
    return -1;
}

int
velo_lang_native_find_in_module(const char *module, const char *name,
                                size_t len)
{
    for (size_t i = 0; i < VELO_NATIVE_COUNT; i++) {
        if (g_natives[i].module != NULL &&
            strcmp(g_natives[i].module, module) == 0 &&
            strlen(g_natives[i].name) == len &&
            memcmp(g_natives[i].name, name, len) == 0) {
            return (int)i;
        }
    }
    return -1;
}

bool
velo_lang_native_is_pure(const char *name, size_t len, const char **dunder)
{
    int i = velo_lang_native_find(name, len);
    if (i < 0 || !g_natives[i].pure) {
        return false;
    }
    *dunder = g_natives[i].pure_unless_dunder;
    return true;
}

bool
velo_lang_native_compile_time_ok(const velo_lang_native_t *row)
{
    return row != NULL && row->uses == VELO_NAT_USES_NONE &&
           row->touches == VELO_NAT_TOUCHES_NONE && !row->address;
}

bool
velo_lang_native_arg_is_int(const char *name, size_t len, size_t index)
{
    int i = velo_lang_native_find(name, len);
    return i >= 0 && index < 8 && ((g_natives[i].int_args >> index) & 1u) != 0;
}

bool
velo_lang_native_arg_is_char(const char *name, size_t len, size_t index)
{
    int i = velo_lang_native_find(name, len);
    return i >= 0 && index < 8 && ((g_natives[i].char_args >> index) & 1u) != 0;
}

const velo_lang_native_t *
velo_lang_native_at(int index)
{
    if (index < 0 || (size_t)index >= VELO_NATIVE_COUNT) {
        return NULL;
    }
    return &g_natives[index];
}
