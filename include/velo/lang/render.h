/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file render.h
 * @brief THE ONE renderer: how a value becomes text on both backends
 *        (docs/rendering-convergence-design.md §4.1, DEC-547-1 (a)).
 *
 * `print`, `str()`, an f-string hole, a derived `__str__`'s fields -- every
 * rendering of a velo value is a walk of that value's STATIC type over its
 * run-time SLOTS. Both backends hold a value the same way:
 * an 8-byte slot an int/bool/char/enum occupies directly, a
 * float by its IEEE bits, a str/bytes as a `velo_cgstr *`, a struct as its
 * object pointer, a list/dict/set as its body pointer, a sum/protocol as a
 * `{int32 tag, obj}` cell. This header walks such slots by a DESCRIPTOR of
 * the static type (@ref velo_lang_render_desc_t, DEC-547-3 (b)) and writes
 * into a SINK (@ref velo_lang_render_sink_t), asking an OPS record (@ref
 * velo_lang_render_ops_t) only for what is the backend's: a user `__str__`
 * (the VM's sub-VM call, native's emitted dispatcher), an enum's string form,
 * and the element columns behind a container pointer (the VM's wrapper
 * objects put the body after an owner word; native's slot IS the body).
 *
 * THE SPELLINGS, each the one copy of a rule read by both
 * (native.c's render_rec and codegen_render.c's lower_render):
 *
 *   int      decimal (`%lld`)        enum     its string form, else decimal
 *   float    the shortest round-trip repr (formatlang.h); an
 *            integral value prints without `.0` (DEC-547-5 (a))
 *   bool     `True` / `False`        None     `None`
 *   str      its bytes, raw at the top level; NESTED (quoted) the escaped
 *            literal `"a\"b\n"` (velo_lang_render_str_repr, DEC-547-6 (b))
 *   char     its UTF-8, quoted and escaped like a str when nested
 *   bytes    its repr `b"…"` at every level (bytesrepr.h)
 *   list     `[a, b]`; a tuple prints list-style too (DEC-547-7 (a))
 *   dict     `{k: v, …}`             set      `{a, b}`, empty `set()`
 *   range    `range(start, stop, step)`
 *   struct   None when its pointer is NULL; else its `__str__` (the ops),
 *            else the opaque `#Name`
 *   sum / protocol  the cell's object as a struct; a NULL cell or object
 *            is None
 *   future `<future>`, channel `<channel>`, file `<file>`, socket
 *            `<socket>`, function `<function>`; anything else `<value>`
 *            (unreachable for a checked program: never the runtime tag)
 *
 * A fault in a user `__str__` is latched in the ops ctx; the walker asks
 * `velo__faulted` before every further element so nothing after a fault
 * is written, and the caller discards the whole staged line.
 * Nothing here faults on its own; an OOM is the sink's @c velo__oom.
 *
 * Dialect: ISO C11 `static inline`, every identifier `velo__`-prefixed so
 * the header can sit inside an emitted unit; depends on the leaf codecs
 * only (cgstr.h, cgkeyed.h's float-slot codec, formatlang.h, bytesrepr.h,
 * utf8.h, type.h) -- never cgrt.h (thread-local latches) and never
 * value.h (the VM's tagged slot), enforced by scripts/check-header-weight.sh.
 */
#ifndef VELO_LANG_RENDER_H
#define VELO_LANG_RENDER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>  /* snprintf (the decimal of an int) */
#include <stdlib.h> /* realloc / free / malloc (the heap sink, a long repr) */
#include <string.h>

#include "velo/lang/bytesrepr.h"  /* velo_bytes_repr_len / _write */
#include "velo/lang/cgkeyed.h"    /* velo_cg_slot_to_f64 (a float slot) */
#include "velo/lang/cgstr.h"      /* velo_cgstr (a str/bytes slot) */
#include "velo/lang/formatlang.h" /* velo_lang_float_shortest_repr */
#include "velo/lang/type.h"       /* velo_lang_type_kind_t */
#include "velo/lang/utf8.h"       /* velo_utf8_encode (a char) */

/* ---- the sink ---------------------------------------------------------- */

/** How a sink's buffer grows: returns a block of @p velo__newcap bytes
 *  carrying the first @p velo__oldcap bytes of @p velo__old (which the
 *  growth may free, abandon or reuse), or NULL on OOM. The emitted C grows
 *  in its arena (cgobj.h's velo_cgstruct_sb_grow_arena); NULL in the sink
 *  selects the heap (realloc), freed by velo_lang_render_sink_free_heap. */
typedef void *(*velo_lang_render_grow_fn)(void *velo__ctx, void *velo__old,
                                          size_t velo__oldcap,
                                          size_t velo__newcap);

/** THE ONE sink every render writes into: a growable byte buffer (NEVER a
 *  stream -- a print line is staged whole and written once, which is what
 *  keeps lines from concurrent tasks intact under `--cores N`).
 *  A ZEROED sink is a heap sink. A failed growth latches
 *  @c velo__oom; every later append is dropped and the caller reports the
 *  OOM in its own contract. The buffer is NOT NUL-terminated: its length is
 *  @c velo__len. */
typedef struct velo_lang_render_sink {
    /** The staged bytes: NULL until the first write. A heap sink's is freed by
     *  velo_lang_render_sink_free_heap; otherwise it lives wherever @c
     * velo__grow allocated it (the emitted C: the task arena). */
    char *velo__buf;
    /** Bytes written; at most @c velo__cap. */
    size_t velo__len;
    /** Bytes allocated (64, then doubling). */
    size_t velo__cap;
    /** Latched by a failed growth; every later write is dropped. */
    bool velo__oom;
    velo_lang_render_grow_fn velo__grow; /**< NULL = the heap (realloc). */
    /** Handed to @c velo__grow as its first argument; unused for the heap. */
    void *velo__grow_ctx;
} velo_lang_render_sink_t;

static inline void
velo_lang_render_sink_init(velo_lang_render_sink_t *velo__sink,
                           velo_lang_render_grow_fn velo__g, void *velo__ctx)
{
    velo__sink->velo__buf = NULL;
    velo__sink->velo__len = 0;
    velo__sink->velo__cap = 0;
    velo__sink->velo__oom = false;
    velo__sink->velo__grow = velo__g;
    velo__sink->velo__grow_ctx = velo__ctx;
}

/** Append @p velo__n bytes of @p velo__p to @p velo__sink. Silent after an
 *  OOM (latched), so a renderer deep in a recursion needs no error return. */
static inline void
velo_lang_sink_write(velo_lang_render_sink_t *velo__sink, const char *velo__p,
                     size_t velo__n)
{
    if (velo__sink->velo__oom || velo__n == 0) {
        return;
    }
    if (velo__sink->velo__len + velo__n > velo__sink->velo__cap) {
        size_t velo__want =
            velo__sink->velo__cap == 0 ? 64 : velo__sink->velo__cap;
        while (velo__want < velo__sink->velo__len + velo__n) {
            velo__want *= 2;
        }
        void *velo__nb =
            velo__sink->velo__grow != NULL
                ? velo__sink->velo__grow(velo__sink->velo__grow_ctx,
                                         velo__sink->velo__buf,
                                         velo__sink->velo__cap, velo__want)
                : realloc(velo__sink->velo__buf, velo__want);
        if (velo__nb == NULL) {
            velo__sink->velo__oom = true;
            return;
        }
        velo__sink->velo__buf = (char *)velo__nb;
        velo__sink->velo__cap = velo__want;
    }
    memcpy(velo__sink->velo__buf + velo__sink->velo__len, velo__p, velo__n);
    velo__sink->velo__len += velo__n;
}

/** Release a HEAP sink's buffer (one grown by the NULL growth rule). */
static inline void
velo_lang_render_sink_free_heap(velo_lang_render_sink_t *velo__sink)
{
    free(velo__sink->velo__buf);
    velo__sink->velo__buf = NULL;
    velo__sink->velo__len = 0;
    velo__sink->velo__cap = 0;
}

/* ---- the descriptor ---------------------------------------------------- */

/** The render-relevant projection of a static type (DEC-547-3 (b)): what
 *  the walker reads, and what an emitter can intern by value. The VM bakes
 *  one per `print` argument at compile time (compiler.c); native emits one
 *  `static const` per rendered type (S2). Children are descriptors too, so
 *  a nested container needs no backend call to find its element's type. */
typedef struct velo_lang_render_desc {
    /** The type's kind: selects the walker's arm and which of the fields below
     *  are meaningful. */
    velo_lang_type_kind_t velo__kind;
    /** A list/set element, a dict value; NULL otherwise. */
    const struct velo_lang_render_desc *velo__elem;
    /** A dict key; NULL otherwise. */
    const struct velo_lang_render_desc *velo__key;
    /** A TUPLE's per-position descriptors (@c velo__nelems of them). A SUM
     *  may carry its variant table here, indexed by the cell's tag (native,
     *  S3): when present, a cell renders by `elems[tag]` -- its `__str__`
     *  dispatch key and its opaque name. NULL otherwise (the VM's cell tag
     *  is a value kind, not a variant index: the VM names the object through
     *  the ops instead). */
    const struct velo_lang_render_desc *const *velo__elems;
    uint32_t velo__nelems;
    /** A TUPLE held BY VALUE (native's `struct velo_tup_…`, S3): the byte
     *  offset of each position in the record the body op hands back, a cell
     *  position inline at its offset. NULL = the positions are 8-byte slots
     *  (the list body a tuple takes inside a container, the VM's tuple). */
    const uint32_t *velo__offsets;
    /** The declared name a STRUCT / SUM / PROTOCOL / ENUM renders opaquely
     *  as `#Name`; NULL = `#struct`. Not owned. */
    const char *velo__name;
    uint32_t velo__name_len;
    /** The declaration as the backend knows it -- the VM's AST decl node
     *  (an enum's string form runs its task; a struct's finds its method),
     *  native's dispatcher key. Opaque to the walker; handed to the ops. */
    const void *velo__ref;
    /** An ENUM's string form (velo_enum_str_form_t, meta.h): 0 = NONE, no
     *  declaration known, so the integer; else the ops render it by name. The
     *  one predicate is velo_lang_enum_str_form, asked when the descriptor
     *  is built, never at render time. */
    uint8_t velo__enum_form;
    /** A by-value TUPLE's per-position C WIDTH in bytes (1, 2, 4 or 8), the
     *  `sizeof` of each `velo__p<i>` member (native emits it beside
     *  @c velo__offsets): an ENUM position is the C enum's own
     *  width (4 under the parity flags, int64_t for a wide enum),
     *  never assumed. A narrow position reads SIGN-EXTENDED (a C enum's
     *  values are all `int`-representable, so this is right whichever
     *  integer type the compiler picked), a BOOL position as 0/1; a cell
     *  position is inline whatever its width. NULL = the S1 rule: every
     *  position 8 bytes except a bool's one. Read only with
     *  @c velo__offsets. */
    const uint8_t *velo__widths;
} velo_lang_render_desc_t;

/* ---- the ops: what stays per backend ---------------------------------- */

/** The element columns behind a container slot, as the body op reports
 *  them: a list/tuple/set's elements, a dict's keys (with @c velo__values
 *  its parallel value column), a range's `{start, stop, step}` (len 3). For
 *  a by-value tuple (@c velo__offsets), @c velo__record is the RECORD's base
 *  address and @c velo__len its arity; @c velo__items stays NULL. */
typedef struct velo_lang_render_body {
    const int64_t *velo__items;
    const int64_t *velo__values;
    int64_t velo__len;
    /** A by-value TUPLE's record (native's `struct velo_tup_…`), read only
     *  byte-wise through memcpy at each position's offset and width. A
     *  separate untyped pointer, never @c velo__items: the record's own
     *  alignment is its widest member's (4 for `Tuple[Dir, bool]`, a C enum
     *  beside a bool), and converting a less-aligned address to `const
     *  int64_t *` is undefined in C11 6.3.2.3p7 even when nothing reads
     *  through it. */
    const void *velo__record;
} velo_lang_render_body_t;

/** The backend's half, the cgkeyed.h / cgstruct.h shape: a record the
 *  caller passes explicitly (never a thread-local hook). A NULL record, or a
 *  NULL callback, is the DEFAULT below each one -- never a crash. */
typedef struct velo_lang_render_ops {
    /** Passed back to every callback below as its first argument; owned by the
     *  caller. */
    void *velo__ctx;
    /** LIST / TUPLE / DICT / SET / RANGE: the columns behind the non-NULL
     *  @p velo__slot of descriptor @p velo__d. The VM hands out its wrapper's
     *  body; native (S3) the slot itself. NULL = the container renders the
     *  inert `<value>` placeholder. */
    void (*velo__body_of)(void *velo__ctx,
                          const velo_lang_render_desc_t *velo__d,
                          int64_t velo__slot,
                          velo_lang_render_body_t *velo__out);
    /** The user `__str__` of struct @p velo__obj (present) written to
     *  @p velo__sink: true = rendered (or a fault latched in the ctx), false
     *  = the struct declares none, so the walker writes the opaque form.
     *  NULL = every struct is opaque. */
    bool (*velo__str_struct)(void *velo__ctx,
                             velo_lang_render_sink_t *velo__sink,
                             const velo_lang_render_desc_t *velo__d,
                             const void *velo__obj);
    /** The string form of enum value @p velo__v of @p velo__d (whose
     *  @c velo__enum_form is not NONE): true = rendered (or faulted), false
     *  = fall back to the integer. NULL = the integer. */
    bool (*velo__str_enum)(void *velo__ctx, velo_lang_render_sink_t *velo__sink,
                           const velo_lang_render_desc_t *velo__d,
                           int64_t velo__v);
    /** The CONCRETE declared name of struct @p velo__obj for the opaque
     *  `#Name` form (the VM reads the object's decl -- a protocol/sum slot's
     *  static descriptor names the protocol, not the variant). NULL = the
     *  descriptor's name. Returns the name, its length in @p velo__len. */
    const char *(*velo__obj_name)(void *velo__ctx, const void *velo__obj,
                                  uint32_t *velo__len);
    /** Whether an earlier callback latched a fault: the walker then writes
     *  nothing more. NULL = never. */
    bool (*velo__faulted)(const void *velo__ctx);
} velo_lang_render_ops_t;

/* ---- the walker -------------------------------------------------------- */

static inline bool
velo_lang_render__faulted(const velo_lang_render_ops_t *velo__ops)
{
    return velo__ops != NULL && velo__ops->velo__faulted != NULL &&
           velo__ops->velo__faulted(velo__ops->velo__ctx);
}

static inline void
velo_lang_render__puts(velo_lang_render_sink_t *velo__sink, const char *velo__s)
{
    velo_lang_sink_write(velo__sink, velo__s, strlen(velo__s));
}

static inline void
velo_lang_render__i64(velo_lang_render_sink_t *velo__sink, int64_t velo__v)
{
    char velo__tmp[32];
    int velo__n =
        snprintf(velo__tmp, sizeof velo__tmp, "%lld", (long long)velo__v);
    if (velo__n > 0) {
        velo_lang_sink_write(velo__sink, velo__tmp, (size_t)velo__n);
    }
}

/** A str/bytes slot's span: NULL for an unwritten slot (renders empty). */
static inline const velo_cgstr *
velo_lang_render__str(int64_t velo__slot)
{
    return (const velo_cgstr *)(uintptr_t)velo__slot;
}

/** A sum/protocol CELL's object word: the second 8-byte word of the pair
 *  (native's velo_cgproto.velo__obj, the VM's velo_lang_value_t.as; both
 *  assert the offset beside their cell type). */
static inline const void *
velo_lang_render__cell_obj(const void *velo__cell)
{
    const void *velo__p;
    memcpy((void *)&velo__p, (const char *)velo__cell + 8, sizeof velo__p);
    return velo__p;
}

/** A cell's tag: the first word's int32. */
static inline int32_t
velo_lang_render__cell_tag(const void *velo__cell)
{
    int32_t velo__t;
    memcpy(&velo__t, velo__cell, sizeof velo__t);
    return velo__t;
}

/** Whether a kind's slot is a CELL pointer (slot.h's rule, one copy for the
 *  by-value tuple's inline positions): SUM, PROTOCOL, ERRUNION, ANY, VAR. */
static inline bool
velo_lang_render__is_cell_kind(velo_lang_type_kind_t velo__k)
{
    return velo__k == VELO_LT_SUM || velo__k == VELO_LT_PROTOCOL ||
           velo__k == VELO_LT_ERRUNION || velo__k == VELO_LT_ANY ||
           velo__k == VELO_LT_VAR;
}

/** The opaque `#Name` of struct @p velo__obj: the ops' concrete name when
 *  it has one, else the descriptor's, else `struct`. */
static inline void
velo_lang_render__opaque(velo_lang_render_sink_t *velo__sink,
                         const velo_lang_render_ops_t *velo__ops,
                         const velo_lang_render_desc_t *velo__d,
                         const void *velo__obj)
{
    const char *velo__name = velo__d->velo__name;
    uint32_t velo__nlen = velo__d->velo__name_len;
    if (velo__ops != NULL && velo__ops->velo__obj_name != NULL) {
        velo__name = velo__ops->velo__obj_name(velo__ops->velo__ctx, velo__obj,
                                               &velo__nlen);
    }
    velo_lang_sink_write(velo__sink, "#", 1);
    if (velo__name != NULL) {
        velo_lang_sink_write(velo__sink, velo__name, velo__nlen);
    } else {
        velo_lang_sink_write(velo__sink, "struct", 6);
    }
}

/** A present struct object: its `__str__` through the ops, else opaque. */
static inline void
velo_lang_render__struct(velo_lang_render_sink_t *velo__sink,
                         const velo_lang_render_ops_t *velo__ops,
                         const velo_lang_render_desc_t *velo__d,
                         const void *velo__obj)
{
    if (velo__ops != NULL && velo__ops->velo__str_struct != NULL &&
        velo__ops->velo__str_struct(velo__ops->velo__ctx, velo__sink, velo__d,
                                    velo__obj)) {
        return;
    }
    velo_lang_render__opaque(velo__sink, velo__ops, velo__d, velo__obj);
}

/**
 * Write the @p velo__n bytes at @p velo__p as a DOUBLE-QUOTED velo string
 * literal (DEC-547-6 (b)): `"` -> `\"`, `\` -> `\\`, a
 * newline / tab / carriage return -> `\n` / `\t` / `\r`, every other
 * control byte (0x00-0x1F, 0x7F) -> `\xHH` (lowercase hex, the bytes repr's
 * spelling, bytesrepr.h); the invisible code points U+0080-U+00A0 (C1
 * controls and NBSP, UTF-8 `C2 80`..`C2 A0`) -> `\xHH` of the CODE POINT
 * (`\xHH` in a str literal is the code point, so it
 * reads back equal); everything else -- printable ASCII and every other byte
 * of a UTF-8 sequence, U+00A1 up included -- verbatim. THE codec of a str or
 * char NESTED in a rendered container (the walker's STRING / CHAR arms) and the
 * one an f-string `!r` will call (still a parse error); a top-level
 * str, a `__str__` result and an enum's string form are never passed through it
 * (they are the value's own text).
 */
static inline void
velo_lang_render_str_repr(velo_lang_render_sink_t *velo__sink,
                          const char *velo__p, size_t velo__n)
{
    static const char velo__hex[] = "0123456789abcdef";
    velo_lang_sink_write(velo__sink, "\"", 1);
    size_t velo__run = 0; /* start of the pending verbatim run */
    for (size_t velo__i = 0; velo__i < velo__n; velo__i++) {
        unsigned char velo__c = (unsigned char)velo__p[velo__i];
        char velo__esc[4];
        size_t velo__elen = 2;
        velo__esc[0] = '\\';
        switch (velo__c) {
        case '"':
            velo__esc[1] = '"';
            break;
        case '\\':
            velo__esc[1] = '\\';
            break;
        case '\n':
            velo__esc[1] = 'n';
            break;
        case '\t':
            velo__esc[1] = 't';
            break;
        case '\r':
            velo__esc[1] = 'r';
            break;
        default: {
            unsigned velo__cp = velo__c;
            size_t velo__w = 1; /* bytes this code point spans */
            if (velo__c == 0xc2 && velo__i + 1 < velo__n &&
                (unsigned char)velo__p[velo__i + 1] >= 0x80 &&
                (unsigned char)velo__p[velo__i + 1] <= 0xa0) {
                velo__cp = (unsigned char)velo__p[velo__i + 1];
                velo__w = 2; /* U+0080-U+00A0 */
            } else if (velo__c >= 0x20 && velo__c != 0x7f) {
                continue; /* verbatim: extends the run */
            }
            velo__esc[1] = 'x';
            velo__esc[2] = velo__hex[velo__cp >> 4];
            velo__esc[3] = velo__hex[velo__cp & 0xf];
            velo__elen = 4;
            velo_lang_sink_write(velo__sink, velo__p + velo__run,
                                 velo__i - velo__run);
            velo_lang_sink_write(velo__sink, velo__esc, velo__elen);
            velo__i += velo__w - 1;
            velo__run = velo__i + 1;
            continue;
        }
        }
        velo_lang_sink_write(velo__sink, velo__p + velo__run,
                             velo__i - velo__run);
        velo_lang_sink_write(velo__sink, velo__esc, velo__elen);
        velo__run = velo__i + 1;
    }
    velo_lang_sink_write(velo__sink, velo__p + velo__run, velo__n - velo__run);
    velo_lang_sink_write(velo__sink, "\"", 1);
}

static inline void
velo_lang_render_slot(velo_lang_render_sink_t *velo__sink,
                      const velo_lang_render_ops_t *velo__ops,
                      const velo_lang_render_desc_t *velo__d,
                      int64_t velo__slot, bool velo__quoted);

/** Refresh @p velo__b, the body of container @p velo__slot, before position
 *  @p velo__i: rendering an element runs user code (`__str__`), which can
 *  grow or shrink the container, so a column read before it may be gone.
 *  false when @p velo__i is past the current length. A by-value tuple's record
 * does not move and is left alone. */
static inline bool
velo_lang_render__refresh(const velo_lang_render_ops_t *velo__ops,
                          const velo_lang_render_desc_t *velo__d,
                          int64_t velo__slot, velo_lang_render_body_t *velo__b,
                          int64_t velo__i)
{
    if (velo__d->velo__offsets != NULL) {
        return true;
    }
    velo_lang_render_body_t velo__now = {NULL, NULL, 0, NULL};
    velo__ops->velo__body_of(velo__ops->velo__ctx, velo__d, velo__slot,
                             &velo__now);
    if (velo__i >= velo__now.velo__len) {
        return false;
    }
    *velo__b = velo__now;
    return true;
}

/** The by-value record member at @p velo__at read at its width @p velo__w,
 *  sign-extended: a narrower member (a C enum, a bool, a cell's int32 tag)
 *  never reads 8 bytes, which would splice the padding or the next member
 *  into the value. Every other member is 8 bytes (an int64_t, a double's
 *  bits, a pointer). */
static inline int64_t
velo_lang_render__member(const unsigned char *velo__at, uint8_t velo__w)
{
    if (velo__w == 1) {
        int8_t velo__n8;
        memcpy(&velo__n8, velo__at, sizeof velo__n8);
        return velo__n8;
    }
    if (velo__w == 2) {
        int16_t velo__n16;
        memcpy(&velo__n16, velo__at, sizeof velo__n16);
        return velo__n16;
    }
    if (velo__w == 4) {
        int32_t velo__n32;
        memcpy(&velo__n32, velo__at, sizeof velo__n32);
        return velo__n32;
    }
    int64_t velo__v;
    memcpy(&velo__v, velo__at, sizeof velo__v);
    return velo__v;
}

/** Is @p velo__d a `T | None` over a POINTER payload (no member offsets)?
 *  Its slot is then the payload's own pointer, 0 = None (docs/
 *  optional-design.md DEC-OPT-4 (a)). Readers: velo_lang_render_slot's
 *  VELO_LT_OPTIONAL arm and the VM's print-slot rebuild (native.c
 *  velo_lang_render_line). */
static inline bool
velo_lang_render_desc_is_ptr_optional(const velo_lang_render_desc_t *velo__d)
{
    return velo__d->velo__kind == VELO_LT_OPTIONAL &&
           velo__d->velo__offsets == NULL && velo__d->velo__elem != NULL;
}

/** The slot of position @p velo__i of a list body or by-value tuple record
 *  @p velo__b, by @p velo__d (the tuple's descriptor, or a list's). */
static inline int64_t
velo_lang_render__position(const velo_lang_render_desc_t *velo__d,
                           const velo_lang_render_body_t *velo__b,
                           int64_t velo__i,
                           const velo_lang_render_desc_t *velo__pd)
{
    if (velo__d->velo__offsets == NULL) {
        return velo__b->velo__items[velo__i];
    }
    const unsigned char *velo__at =
        (const unsigned char *)velo__b->velo__record +
        velo__d->velo__offsets[velo__i];
    if (velo__pd != NULL &&
        (velo_lang_render__is_cell_kind(velo__pd->velo__kind) ||
         velo__pd->velo__kind == VELO_LT_TUPLE ||
         (velo__pd->velo__kind == VELO_LT_OPTIONAL &&
          velo__pd->velo__offsets != NULL))) {
        /* The inline cell itself -- or, for a NESTED by-value tuple or a
         * by-value `T | None`, the inline record: its slot IS its record's
         * address (the body op's VELO_LT_TUPLE arm, the OPTIONAL render
         * arm), exactly as a container's slot holds it. */
        return (int64_t)(uintptr_t)velo__at;
    }
    if (velo__pd != NULL && velo__pd->velo__kind == VELO_LT_BOOL) {
        /* A by-value record's bool member is ONE byte (native emits `bool
         * velo__p0`), never the 8-byte slot a container holds: read its
         * width, or the padding after it (indeterminate) would render, and
         * a trailing bool would read past the record. */
        bool velo__bv;
        memcpy(&velo__bv, velo__at, sizeof velo__bv);
        return velo__bv ? 1 : 0;
    }
    return velo_lang_render__member(
        velo__at, velo__d->velo__widths != NULL ? velo__d->velo__widths[velo__i]
                                                : (uint8_t)8);
}

/** A list, tuple, dict, set or range slot through the body op. */
static inline void
velo_lang_render__container(velo_lang_render_sink_t *velo__sink,
                            const velo_lang_render_ops_t *velo__ops,
                            const velo_lang_render_desc_t *velo__d,
                            int64_t velo__slot)
{
    if (velo__slot == 0) {
        velo_lang_render__puts(velo__sink, "None");
        return;
    }
    if (velo__ops == NULL || velo__ops->velo__body_of == NULL) {
        velo_lang_render__puts(velo__sink, "<value>");
        return;
    }
    velo_lang_render_body_t velo__b = {NULL, NULL, 0, NULL};
    velo__ops->velo__body_of(velo__ops->velo__ctx, velo__d, velo__slot,
                             &velo__b);
    /* A by-value tuple's positions live in its RECORD, never in a slot
     * column: an op that filled only the column renders the
     * placeholder rather than reading a record through it. */
    if (velo__d->velo__offsets != NULL) {
        if (velo__b.velo__record == NULL ||
            velo__d->velo__kind != VELO_LT_TUPLE) {
            velo_lang_render__puts(velo__sink, "<value>");
            return;
        }
    } else if (velo__b.velo__items == NULL ||
               (velo__d->velo__kind == VELO_LT_DICT &&
                velo__b.velo__values == NULL)) {
        /* A body op that filled no column: an EMPTY body may well have none
         * yet (nothing is read); one that claims elements, or a range (three
         * slots always), renders the placeholder -- never a read. */
        if (velo__b.velo__len > 0 || velo__d->velo__kind == VELO_LT_RANGE) {
            velo_lang_render__puts(velo__sink, "<value>");
            return;
        }
        velo__b.velo__len = 0;
    }
    if (velo__d->velo__kind == VELO_LT_RANGE && velo__b.velo__len < 3) {
        velo_lang_render__puts(velo__sink, "<value>");
        return;
    }
    /* A by-value tuple record has exactly its arity of offsets: never index
     * the offset table past them, whatever the op reported as its len. */
    if (velo__d->velo__offsets != NULL &&
        velo__b.velo__len > (int64_t)velo__d->velo__nelems) {
        velo__b.velo__len = (int64_t)velo__d->velo__nelems;
    }
    /* The length at the start bounds the walk: `__str__` cannot extend it. */
    const int64_t velo__n = velo__b.velo__len;
    switch (velo__d->velo__kind) {
    case VELO_LT_LIST:
    case VELO_LT_TUPLE: /* a tuple prints list-style (DEC-547-7 (a)) */
        velo_lang_sink_write(velo__sink, "[", 1);
        for (int64_t velo__i = 0; velo__i < velo__n; velo__i++) {
            /* An OOM drops the rest: stop walking, as a fault does. */
            if (velo_lang_render__faulted(velo__ops) || velo__sink->velo__oom) {
                return;
            }
            if (!velo_lang_render__refresh(velo__ops, velo__d, velo__slot,
                                           &velo__b, velo__i)) {
                break;
            }
            /* A heterogeneous tuple has NO uniform element -- each position
             * renders by ITS OWN descriptor. */
            const velo_lang_render_desc_t *velo__pd =
                velo__d->velo__kind == VELO_LT_TUPLE &&
                        velo__d->velo__elems != NULL &&
                        velo__i < (int64_t)velo__d->velo__nelems
                    ? velo__d->velo__elems[velo__i]
                    : velo__d->velo__elem;
            if (velo__i > 0) {
                velo_lang_sink_write(velo__sink, ", ", 2);
            }
            velo_lang_render_slot(velo__sink, velo__ops, velo__pd,
                                  velo_lang_render__position(velo__d, &velo__b,
                                                             velo__i, velo__pd),
                                  true);
        }
        velo_lang_sink_write(velo__sink, "]", 1);
        return;
    case VELO_LT_DICT:
        velo_lang_sink_write(velo__sink, "{", 1);
        for (int64_t velo__i = 0; velo__i < velo__n; velo__i++) {
            /* An OOM drops the rest: stop walking, as a fault does. */
            if (velo_lang_render__faulted(velo__ops) || velo__sink->velo__oom) {
                return;
            }
            if (!velo_lang_render__refresh(velo__ops, velo__d, velo__slot,
                                           &velo__b, velo__i)) {
                break;
            }
            if (velo__i > 0) {
                velo_lang_sink_write(velo__sink, ", ", 2);
            }
            /* Read now: rendering the key runs user code too. */
            int64_t velo__value = velo__b.velo__values[velo__i];
            velo_lang_render_slot(velo__sink, velo__ops, velo__d->velo__key,
                                  velo__b.velo__items[velo__i], true);
            velo_lang_sink_write(velo__sink, ": ", 2);
            velo_lang_render_slot(velo__sink, velo__ops, velo__d->velo__elem,
                                  velo__value, true);
        }
        velo_lang_sink_write(velo__sink, "}", 1);
        return;
    case VELO_LT_SET:
        if (velo__b.velo__len == 0) {
            velo_lang_render__puts(velo__sink, "set()");
            return;
        }
        velo_lang_sink_write(velo__sink, "{", 1);
        for (int64_t velo__i = 0; velo__i < velo__n; velo__i++) {
            /* An OOM drops the rest: stop walking, as a fault does. */
            if (velo_lang_render__faulted(velo__ops) || velo__sink->velo__oom) {
                return;
            }
            if (!velo_lang_render__refresh(velo__ops, velo__d, velo__slot,
                                           &velo__b, velo__i)) {
                break;
            }
            if (velo__i > 0) {
                velo_lang_sink_write(velo__sink, ", ", 2);
            }
            velo_lang_render_slot(velo__sink, velo__ops, velo__d->velo__elem,
                                  velo__b.velo__items[velo__i], true);
        }
        velo_lang_sink_write(velo__sink, "}", 1);
        return;
    case VELO_LT_RANGE: /* the three slots {start, stop, step} */
        velo_lang_render__puts(velo__sink, "range(");
        velo_lang_render__i64(velo__sink, velo__b.velo__items[0]);
        velo_lang_sink_write(velo__sink, ", ", 2);
        velo_lang_render__i64(velo__sink, velo__b.velo__items[1]);
        velo_lang_sink_write(velo__sink, ", ", 2);
        velo_lang_render__i64(velo__sink, velo__b.velo__items[2]);
        velo_lang_sink_write(velo__sink, ")", 1);
        return;
    default: /* not a container kind: unreachable (the caller's switch) */
        velo_lang_render__puts(velo__sink, "<value>");
        return;
    }
}

/**
 * Render the value in @p velo__slot, of the static type @p velo__d, into
 * @p velo__sink: THE walker. @p velo__quoted is true for a value NESTED in a
 * container (a str/char then prints `"…"`), false at the top level (`print`'s
 * argument, `str(x)`, a derived `__str__`'s field: raw). A NULL @p velo__d
 * (an unchecked value) renders the inert `<value>` placeholder -- never a
 * runtime tag.
 */
static inline void
velo_lang_render_slot(velo_lang_render_sink_t *velo__sink,
                      const velo_lang_render_ops_t *velo__ops,
                      const velo_lang_render_desc_t *velo__d,
                      int64_t velo__slot, bool velo__quoted)
{
    switch (velo__d != NULL ? velo__d->velo__kind : VELO_LT_ANY) {
    case VELO_LT_INT:
        velo_lang_render__i64(velo__sink, velo__slot);
        return;
    case VELO_LT_ENUM:
        if (velo__d->velo__enum_form != 0 && velo__ops != NULL &&
            velo__ops->velo__str_enum != NULL &&
            velo__ops->velo__str_enum(velo__ops->velo__ctx, velo__sink, velo__d,
                                      velo__slot)) {
            return;
        }
        velo_lang_render__i64(velo__sink, velo__slot);
        return;
    case VELO_LT_FLOAT: {
        char velo__tmp[32];
        long velo__n = velo_lang_float_shortest_repr(
            velo__tmp, sizeof velo__tmp, velo_cg_slot_to_f64(velo__slot));
        if (velo__n > 0) {
            velo_lang_sink_write(velo__sink, velo__tmp, (size_t)velo__n);
        }
        return;
    }
    case VELO_LT_BOOL:
        velo_lang_render__puts(velo__sink, velo__slot != 0 ? "True" : "False");
        return;
    case VELO_LT_NONE:
        velo_lang_render__puts(velo__sink, "None");
        return;
    case VELO_LT_STRING: {
        /* Raw at the top level; NESTED, the escaped literal (DEC-547-6 (b),
         * `["a\"b"]` is re-parseable, never ambiguous). */
        const velo_cgstr *velo__s = velo_lang_render__str(velo__slot);
        const char *velo__b = velo__s != NULL ? velo__s->velo__bytes : "";
        size_t velo__bn = velo__s != NULL ? (size_t)velo__s->velo__len : 0;
        if (velo__quoted) {
            velo_lang_render_str_repr(velo__sink, velo__b, velo__bn);
        } else {
            velo_lang_sink_write(velo__sink, velo__b, velo__bn);
        }
        return;
    }
    case VELO_LT_BYTES: {
        /* The repr `b"…"` at top level AND nested --
         * the one place a bytes differs from the str it shares a runtime
         * object with; `quoted` adds nothing, the repr carries its own
         * delimiters. A small stack buffer covers the common case; a longer
         * repr goes through one malloc (NULL -> the inert placeholder). */
        const velo_cgstr *velo__s = velo_lang_render__str(velo__slot);
        const char *velo__bytes = velo__s != NULL ? velo__s->velo__bytes : "";
        size_t velo__blen = velo__s != NULL ? (size_t)velo__s->velo__len : 0;
        char velo__stack[128];
        size_t velo__rn = velo_bytes_repr_len(velo__bytes, velo__blen);
        char *velo__rb = velo__rn <= sizeof velo__stack
                             ? velo__stack
                             : (char *)malloc(velo__rn);
        if (velo__rb == NULL) {
            velo_lang_render__puts(velo__sink, "b\"...\"");
            return;
        }
        velo_bytes_repr_write(velo__rb, velo__bytes, velo__blen);
        velo_lang_sink_write(velo__sink, velo__rb, velo__rn);
        if (velo__rb != velo__stack) {
            free(velo__rb);
        }
        return;
    }
    case VELO_LT_CHAR: {
        /* A char prints as its UTF-8 (str stays bytes; a char is a code
         * point), quoted like a str when nested. */
        char velo__enc[4];
        int velo__nb = velo_utf8_encode(velo__slot, velo__enc);
        size_t velo__cn = velo__nb > 0 ? (size_t)velo__nb : 0;
        if (velo__quoted) {
            velo_lang_render_str_repr(velo__sink, velo__enc, velo__cn);
        } else {
            velo_lang_sink_write(velo__sink, velo__enc, velo__cn);
        }
        return;
    }
    case VELO_LT_LIST:
    case VELO_LT_TUPLE:
    case VELO_LT_DICT:
    case VELO_LT_SET:
    case VELO_LT_RANGE:
        velo_lang_render__container(velo__sink, velo__ops, velo__d, velo__slot);
        return;
    case VELO_LT_STRUCT: {
        /* A nullable struct reference that is None is the NULL object
         * pointer: "None", never a `__str__` call. */
        const void *velo__obj = (const void *)(uintptr_t)velo__slot;
        if (velo__obj == NULL) {
            velo_lang_render__puts(velo__sink, "None");
            return;
        }
        velo_lang_render__struct(velo__sink, velo__ops, velo__d, velo__obj);
        return;
    }
    case VELO_LT_SUM:
    case VELO_LT_PROTOCOL: {
        /* The slot is a {tag, obj} cell (the arena cell a container holds,
         * the address of a by-value velo_cgproto / velo_lang_value_t at the
         * top level or inline in a record). A NULL cell or object is None;
         * a SUM's variant table (velo__elems, by tag) picks the variant's
         * descriptor when the backend emitted one. */
        const void *velo__cell = (const void *)(uintptr_t)velo__slot;
        const void *velo__obj =
            velo__cell != NULL ? velo_lang_render__cell_obj(velo__cell) : NULL;
        if (velo__obj == NULL) {
            velo_lang_render__puts(velo__sink, "None");
            return;
        }
        const velo_lang_render_desc_t *velo__vd = velo__d;
        if (velo__d->velo__elems != NULL) {
            int32_t velo__tag = velo_lang_render__cell_tag(velo__cell);
            if (velo__tag >= 0 && (uint32_t)velo__tag < velo__d->velo__nelems &&
                velo__d->velo__elems[velo__tag] != NULL) {
                velo__vd = velo__d->velo__elems[velo__tag];
            }
        }
        velo_lang_render__struct(velo__sink, velo__ops, velo__vd, velo__obj);
        return;
    }
    case VELO_LT_OPTIONAL: {
        /* `T | None`: the slot is the optional's address, a record whose
         * @c velo__offsets / @c velo__widths name its two members --
         * position 0 the presence (the VM cell's int32 tag, 0 = None;
         * native's `bool velo__present`), position 1 the payload, rendered
         * by @c velo__elem. A NULL record is None. With no offsets the
         * payload is a POINTER and the slot is that pointer, 0 = None. */
        const unsigned char *velo__rec =
            (const unsigned char *)(uintptr_t)velo__slot;
        if (velo__rec != NULL &&
            velo_lang_render_desc_is_ptr_optional(velo__d)) {
            velo_lang_render_slot(velo__sink, velo__ops, velo__d->velo__elem,
                                  velo__slot, velo__quoted);
            return;
        }
        if (velo__rec == NULL || velo__d->velo__offsets == NULL ||
            velo__d->velo__widths == NULL ||
            velo_lang_render__member(velo__rec + velo__d->velo__offsets[0],
                                     velo__d->velo__widths[0]) == 0) {
            velo_lang_render__puts(velo__sink, "None");
            return;
        }
        velo_lang_render_slot(
            velo__sink, velo__ops, velo__d->velo__elem,
            velo_lang_render__member(velo__rec + velo__d->velo__offsets[1],
                                     velo__d->velo__widths[1]),
            velo__quoted);
        return;
    }
    case VELO_LT_FUTURE:
        velo_lang_render__puts(velo__sink, "<future>");
        return;
    case VELO_LT_CHAN:
        velo_lang_render__puts(velo__sink, "<channel>");
        return;
    case VELO_LT_FILE:
        velo_lang_render__puts(velo__sink, "<file>");
        return;
    case VELO_LT_SOCKET:
        velo_lang_render__puts(velo__sink, "<socket>");
        return;
    case VELO_LT_FUNC:
        velo_lang_render__puts(velo__sink, "<function>");
        return;
    default:
        /* Unreachable for a checked program: a NULL / `any` / unresolved-var
         * type cannot reach a value render. An inert placeholder -- never a
         * runtime-tag dispatch. */
        velo_lang_render__puts(velo__sink, "<value>");
        return;
    }
}

/**
 * Render a `print` LINE: the @p velo__n values in @p velo__slots (each of the
 * static type @p velo__ds[i]) space-separated, unquoted at the top level, and
 * a trailing newline -- into @p velo__sink. The caller writes the staged
 * line with ONE write, and only when nothing faulted (the ops ctx says).
 */
static inline void
velo_lang_render_slots_ix(velo_lang_render_sink_t *velo__sink,
                          const velo_lang_render_ops_t *velo__ops,
                          const velo_lang_render_desc_t *const *velo__ds,
                          const uint32_t *velo__ix, const int64_t *velo__slots,
                          size_t velo__n);

static inline void
velo_lang_render_slots_sep(velo_lang_render_sink_t *velo__sink,
                           const velo_lang_render_ops_t *velo__ops,
                           const velo_lang_render_desc_t *const *velo__ds,
                           const uint32_t *velo__ix, const int64_t *velo__slots,
                           size_t velo__n, const velo_cgstr *velo__sep,
                           const velo_cgstr *velo__end);

static inline void
velo_lang_render_slots(velo_lang_render_sink_t *velo__sink,
                       const velo_lang_render_ops_t *velo__ops,
                       const velo_lang_render_desc_t *const *velo__ds,
                       const int64_t *velo__slots, size_t velo__n)
{
    velo_lang_render_slots_ix(velo__sink, velo__ops, velo__ds, NULL,
                              velo__slots, velo__n);
}

/**
 * velo_lang_render_slots with the descriptors named INDIRECTLY: value @p i
 * renders by `velo__ds[velo__ix[i]]` -- a print site that holds only indices
 * into a table defined after it (native: the unit's interned descriptor
 * table, emitted after the bodies). @p velo__ix NULL = the
 * direct form (value @p i by `velo__ds[i]`). The one copy of the line rule.
 */
static inline void
velo_lang_render_slots_ix(velo_lang_render_sink_t *velo__sink,
                          const velo_lang_render_ops_t *velo__ops,
                          const velo_lang_render_desc_t *const *velo__ds,
                          const uint32_t *velo__ix, const int64_t *velo__slots,
                          size_t velo__n)
{
    velo_lang_render_slots_sep(velo__sink, velo__ops, velo__ds, velo__ix,
                               velo__slots, velo__n, NULL, NULL);
}

/**
 * The line rule with `print`'s `sep=` and `end=`: @p velo__sep goes between
 * the values and @p velo__end after the last (a NULL one is the default,
 * " " and "\n"; a present one, even the empty string, is used as given).
 */
static inline void
velo_lang_render_slots_sep(velo_lang_render_sink_t *velo__sink,
                           const velo_lang_render_ops_t *velo__ops,
                           const velo_lang_render_desc_t *const *velo__ds,
                           const uint32_t *velo__ix, const int64_t *velo__slots,
                           size_t velo__n, const velo_cgstr *velo__sep,
                           const velo_cgstr *velo__end)
{
    for (size_t velo__i = 0; velo__i < velo__n; velo__i++) {
        if (velo_lang_render__faulted(velo__ops)) {
            return;
        }
        if (velo__i > 0) {
            if (velo__sep != NULL) {
                velo_lang_sink_write(velo__sink, velo__sep->velo__bytes,
                                     (size_t)velo__sep->velo__len);
            } else {
                velo_lang_sink_write(velo__sink, " ", 1);
            }
        }
        size_t velo__at = velo__ix != NULL ? velo__ix[velo__i] : velo__i;
        velo_lang_render_slot(velo__sink, velo__ops,
                              velo__ds != NULL ? velo__ds[velo__at] : NULL,
                              velo__slots[velo__i], false);
    }
    if (velo__end != NULL) {
        velo_lang_sink_write(velo__sink, velo__end->velo__bytes,
                             (size_t)velo__end->velo__len);
    } else {
        velo_lang_sink_write(velo__sink, "\n", 1);
    }
}

/* ---- the two result printers ---------------------------- */

/**
 * `--print-result`'s line (src/velo/main_lang.c's print_lang_value and the
 * native driver, tests/system/codegen_driver.c): main's scalar result @p
 * velo__slot of kind @p velo__kind rendered by THE walker and a newline, into
 * @p velo__sink. The descriptor's enum form is NONE and there are no ops, so
 * an ENUM result renders as its INTEGER even when the enum has a string
 * form (docs/lang/README.md `--print-result`, the documented asymmetry with
 * `print`); a float is the shortest round-trip repr, a char its UTF-8, the
 * rest print's own spellings. Returns false (nothing written) for a kind no
 * checked `main` can return (the caller names it loudly).
 */
static inline bool
velo_lang_render_result_line(velo_lang_render_sink_t *velo__sink,
                             velo_lang_type_kind_t velo__kind,
                             int64_t velo__slot)
{
    switch (velo__kind) {
    case VELO_LT_INT:
    case VELO_LT_ENUM:
    case VELO_LT_FLOAT:
    case VELO_LT_BOOL:
    case VELO_LT_NONE:
    case VELO_LT_CHAR:
        break;
    default:
        return false;
    }
    velo_lang_render_desc_t velo__d;
    memset(&velo__d, 0, sizeof velo__d);
    velo__d.velo__kind = velo__kind; /* enum_form 0 = NONE: the integer */
    velo_lang_render_slot(velo__sink, NULL, &velo__d, velo__slot, false);
    velo_lang_sink_write(velo__sink, "\n", 1);
    return true;
}

/**
 * A fallible `main`'s ERROR LINE text, both backends: `Name:
 * <__str__ text>` when the error struct @p velo__obj (of descriptor
 * @p velo__d, whose name is the struct's) declares a `__str__`
 * (@p velo__has_str), the `__str__` text rendered by THE walker through the
 * backend's @p velo__ops; else -- or when that `__str__` FAULTS, which must
 * never become a second failure to report -- the walker's opaque `#Name`.
 * Appends to @p velo__sink (a fault discards what the `__str__` arm wrote).
 * The caller clears its own fault latch afterwards.
 *
 * An AMBIENT error struct (EOFError, StopIteration, ...) declares no `__str__`:
 * its caller hands its first `str` field as @p velo__text, and the line is
 * `Name: <text>`. NULL for every other struct (the opaque form).
 */
static inline void
velo_lang_render_main_error(velo_lang_render_sink_t *velo__sink,
                            const velo_lang_render_ops_t *velo__ops,
                            const velo_lang_render_desc_t *velo__d,
                            const void *velo__obj, bool velo__has_str,
                            const velo_cgstr *velo__text)
{
    size_t velo__start = velo__sink->velo__len;
    if (!velo__has_str && velo__text != NULL && velo__d->velo__name != NULL) {
        velo_lang_sink_write(velo__sink, velo__d->velo__name,
                             velo__d->velo__name_len);
        velo_lang_sink_write(velo__sink, ": ", 2);
        if (velo__text->velo__len > 0) {
            velo_lang_sink_write(velo__sink, velo__text->velo__bytes,
                                 (size_t)velo__text->velo__len);
        }
        return;
    }
    if (velo__has_str) {
        if (velo__d->velo__name != NULL) {
            velo_lang_sink_write(velo__sink, velo__d->velo__name,
                                 velo__d->velo__name_len);
        } else {
            velo_lang_sink_write(velo__sink, "struct", 6);
        }
        velo_lang_sink_write(velo__sink, ": ", 2);
        velo_lang_render_slot(velo__sink, velo__ops, velo__d,
                              (int64_t)(uintptr_t)velo__obj, false);
        if (!velo_lang_render__faulted(velo__ops)) {
            return;
        }
        if (!velo__sink->velo__oom) {
            velo__sink->velo__len = velo__start;
        }
    }
    /* No ops: the descriptor's own name, never a `__str__` call. */
    velo_lang_render_slot(velo__sink, NULL, velo__d,
                          (int64_t)(uintptr_t)velo__obj, false);
}

/* ---- the stack-first sink (a print line) ---------------- */

/** The growth rule of a sink that STARTS in a caller's stack buffer
 *  (@p velo__ctx): the first growth moves the bytes to the heap, later ones
 *  realloc there. So a short line costs no allocation and a long one
 *  exactly the heap sink's. Release with velo_lang_render_sink_release. */
static inline void *
velo_lang_render_grow_from_stack(void *velo__ctx, void *velo__old,
                                 size_t velo__oldcap, size_t velo__newcap)
{
    if (velo__old == velo__ctx) {
        void *velo__nb = malloc(velo__newcap);
        if (velo__nb != NULL && velo__oldcap > 0) {
            memcpy(velo__nb, velo__old, velo__oldcap);
        }
        return velo__nb;
    }
    return realloc(velo__old, velo__newcap);
}

/** Start @p velo__sink in the @p velo__cap bytes at @p velo__stack. */
static inline void
velo_lang_render_sink_init_stack(velo_lang_render_sink_t *velo__sink,
                                 char *velo__stack, size_t velo__cap)
{
    velo_lang_render_sink_init(velo__sink, velo_lang_render_grow_from_stack,
                               velo__stack);
    velo__sink->velo__buf = velo__stack;
    velo__sink->velo__cap = velo__cap;
}

/** Release a stack-first sink: frees its buffer only once it left the
 *  stack. The sink is then empty with no capacity (a later write starts a
 *  fresh heap block); a second release frees nothing. */
static inline void
velo_lang_render_sink_release(velo_lang_render_sink_t *velo__sink)
{
    if (velo__sink->velo__buf != (char *)velo__sink->velo__grow_ctx) {
        free(velo__sink->velo__buf);
    }
    velo__sink->velo__buf = (char *)velo__sink->velo__grow_ctx;
    velo__sink->velo__len = 0;
    velo__sink->velo__cap = 0;
}

#endif /* VELO_LANG_RENDER_H */
