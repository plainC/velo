/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file imagelang.h
 * @brief The `image` module's `@native` rows (docs/image-design.md sections
 *        3 and 5): the emitted C calls the `velo_imagelang_*` entries, the
 *        VM's rows (native_image.c) the plan forms they share, both over
 *        velo/formats/image.h.
 *
 * image.velo checks every argument before it calls a row (extents, channel
 * count, mean/std lengths, a batch index), so a row handed anything else is
 * a misuse: the VM's faults, the C entry answers an empty result rather than
 * reading outside a block. An OOM in a C entry reports and exits
 * (velo_cgalloc_die: this TU binds no task latch); the VM's row faults the
 * task. `chw` is 1 for the CHW layout, 0 for HWC; `ms` an `Array[F64]` of the
 * C means then the C standard deviations, or empty.
 */
#ifndef VELO_LANG_IMAGELANG_H
#define VELO_LANG_IMAGELANG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h"           /* velo_arena_t: a result's arena */
#include "velo/formats/image.h"   /* velo_image_view_t */
#include "velo/lang/dtype.h"      /* velo_dtype_t */
#include "velo/lang/tensorkern.h" /* velo_tensor_ref_t */

struct velo_cgarray;
struct velo_cgstr;

/** One conversion, checked: its source view, format, mean/std and the
 *  shape of what it makes. */
typedef struct velo_imagelang_plan {
    velo_image_view_t src;
    velo_image_fmt_t fmt;
    bool chw;
    bool has_ms;
    double ms[8];
    int64_t shape[3]; /**< the result's: [C, H, W] or [H, W, C] */
} velo_imagelang_plan_t;

/** @brief Is @p t one compact block: row-major strides, offset 0? */
bool velo_imagelang_compact_ref(const velo_tensor_ref_t *t);

/** @brief Plan `to_tensor` of the rank-3 pixels @p px (any sample format):
 *  false when @p px or @p ms is not one the module passes. */
bool velo_imagelang_plan_to(velo_imagelang_plan_t *p,
                            const velo_tensor_ref_t *px, int64_t chw,
                            const velo_tensor_ref_t *ms);

/** @brief Plan `from_tensor` of the rank-3 F32 @p t (a view of any
 *  strides): false when it is not one the module passes. The result is
 *  [H, W, C]. */
bool velo_imagelang_plan_from(velo_imagelang_plan_t *p,
                              const velo_tensor_ref_t *t, int64_t chw,
                              const velo_tensor_ref_t *ms);

/** @brief Run planned @p p into the compact block @p dst at element
 *  @p base (of the shape the plan answered): floats for a `to` plan, 8-bit
 *  samples for a `from` plan. */
void velo_imagelang_run(const velo_imagelang_plan_t *p, bool to_f32,
                        unsigned char *dst, int64_t base);

/** @brief `image._compact8(px)` (and `_compact16`, `_compact_f32`). */
bool velo_imagelang_compact8(struct velo_cgarray *px);
/** @brief See velo_imagelang_compact8. */
bool velo_imagelang_compact16(struct velo_cgarray *px);
/** @brief See velo_imagelang_compact8. */
bool velo_imagelang_compact_f32(struct velo_cgarray *px);

/** @brief `image._to_tensor8(px, chw, ms)`: a new F32 tensor, minted in
 *  @p velo__arena. */
struct velo_cgarray *velo_imagelang_to_tensor8(velo_arena_t *velo__arena,
                                               struct velo_cgarray *px,
                                               int64_t chw,
                                               struct velo_cgarray *ms);
/** @brief See velo_imagelang_to_tensor8 (16-bit pixels). */
struct velo_cgarray *velo_imagelang_to_tensor16(velo_arena_t *velo__arena,
                                                struct velo_cgarray *px,
                                                int64_t chw,
                                                struct velo_cgarray *ms);
/** @brief See velo_imagelang_to_tensor8 (float pixels). */
struct velo_cgarray *velo_imagelang_to_tensor_f32(velo_arena_t *velo__arena,
                                                  struct velo_cgarray *px,
                                                  int64_t chw,
                                                  struct velo_cgarray *ms);

/** @brief `image._put8(out, i, px, chw, ms)`: image @p i of the F32 batch
 *  @p out written from @p px; 0, or -1 for a misuse (nothing written). */
int64_t velo_imagelang_put8(struct velo_cgarray *out, int64_t i,
                            struct velo_cgarray *px, int64_t chw,
                            struct velo_cgarray *ms);
/** @brief See velo_imagelang_put8 (16-bit pixels). */
int64_t velo_imagelang_put16(struct velo_cgarray *out, int64_t i,
                             struct velo_cgarray *px, int64_t chw,
                             struct velo_cgarray *ms);
/** @brief See velo_imagelang_put8 (float pixels). */
int64_t velo_imagelang_put_f32(struct velo_cgarray *out, int64_t i,
                               struct velo_cgarray *px, int64_t chw,
                               struct velo_cgarray *ms);

/** @brief `image._from_tensor(t, chw, ms)`: new 8-bit pixels [H, W, C]. */
struct velo_cgarray *velo_imagelang_from_tensor(velo_arena_t *velo__arena,
                                                struct velo_cgarray *t,
                                                int64_t chw,
                                                struct velo_cgarray *ms);

/* ---- The ops (docs/image-design.md section 4) ------------------------ */

/** An op of `_op8` / `_op16` / `_op_f32` (image.velo's `_OP_*`), and what
 *  its four integer arguments are. */
enum {
    VELO_IMAGELANG_OP_CROP = 0,      /**< x, y, width, height */
    VELO_IMAGELANG_OP_FLIP_H = 1,    /**< none */
    VELO_IMAGELANG_OP_FLIP_V = 2,    /**< none */
    VELO_IMAGELANG_OP_ROTATE90 = 3,  /**< quarter turns anticlockwise, 0..3 */
    VELO_IMAGELANG_OP_SWAP_RB = 4,   /**< none; C of 3 or 4 */
    VELO_IMAGELANG_OP_CONVERT = 5,   /**< the channel count wanted, 1..4 */
    VELO_IMAGELANG_OP_TO_LINEAR = 6, /**< none */
    VELO_IMAGELANG_OP_TO_SRGB = 7,   /**< none */
    VELO_IMAGELANG_OP_RESIZE = 8,    /**< width, height, a Filter */
    VELO_IMAGELANG_OP_REQUANT = 9    /**< the velo_image_fmt_t wanted */
};

/** One op, checked: the view it reads (a crop, flip or rotation already
 *  spelled in its origin and strides), what it makes and how. */
typedef struct velo_imagelang_op {
    velo_image_view_t src;
    velo_image_fmt_t fmt;  /**< the source's samples */
    velo_image_fmt_t dfmt; /**< the result's samples */
    int64_t op;
    int64_t arg;      /**< CONVERT's channel count, RESIZE's filter */
    int perm[4];      /**< the channel each result channel copies */
    int64_t shape[3]; /**< the result's [H, W, C] */
} velo_imagelang_op_t;

/** @brief The storage format of samples @p f. */
velo_dtype_t velo_imagelang_dtype_of(velo_image_fmt_t f);

/** @brief Plan op @p op of the rank-3 pixels @p px (any sample format, any
 *  strides) with arguments @p a .. @p d: false when anything is not what
 *  image.velo passes (an extent below 1, a crop past the image, a result
 *  past VELO_ARRAY_MAX_LEN samples, an unknown op). */
bool velo_imagelang_plan_op(velo_imagelang_op_t *p, const velo_tensor_ref_t *px,
                            int64_t op, int64_t a, int64_t b, int64_t c,
                            int64_t d);

/** @brief Run planned @p p into a compact block @p dst of its shape and
 *  result format; false when a resize's work buffer could not be
 *  allocated. */
bool velo_imagelang_run_op(const velo_imagelang_op_t *p, unsigned char *dst);

/** @brief `image._op8(px, op, a, b, c, d)`: new 8-bit pixels, minted in
 *  @p velo__arena. */
struct velo_cgarray *velo_imagelang_op8(velo_arena_t *velo__arena,
                                        struct velo_cgarray *px, int64_t op,
                                        int64_t a, int64_t b, int64_t c,
                                        int64_t d);
/** @brief See velo_imagelang_op8 (16-bit pixels). */
struct velo_cgarray *velo_imagelang_op16(velo_arena_t *velo__arena,
                                         struct velo_cgarray *px, int64_t op,
                                         int64_t a, int64_t b, int64_t c,
                                         int64_t d);
/** @brief See velo_imagelang_op8 (float pixels). */
struct velo_cgarray *velo_imagelang_op_f32(velo_arena_t *velo__arena,
                                           struct velo_cgarray *px, int64_t op,
                                           int64_t a, int64_t b, int64_t c,
                                           int64_t d);
/** @brief `image._to16_from8(px)`: the 16-bit samples of 8-bit @p px. */
struct velo_cgarray *velo_imagelang_to16_from8(velo_arena_t *velo__arena,
                                               struct velo_cgarray *px);
/** @brief `image._to8_from16(px)`: the 8-bit samples of 16-bit @p px. */
struct velo_cgarray *velo_imagelang_to8_from16(velo_arena_t *velo__arena,
                                               struct velo_cgarray *px);
/** @brief `image._to16_from_f32(px)`: the 16-bit samples of float @p px. */
struct velo_cgarray *velo_imagelang_to16_from_f32(velo_arena_t *velo__arena,
                                                  struct velo_cgarray *px);

/* ---- PNG (velo/formats/png.h) ---------------------------------------- */

/** The slots of `_png_info`'s vector: the status, the error's offset, then
 *  velo_png_info_t's fields. */
enum {
    VELO_IMAGELANG_PNG_STATUS = 0,
    VELO_IMAGELANG_PNG_OFFSET = 1,
    VELO_IMAGELANG_PNG_WIDTH = 2,
    VELO_IMAGELANG_PNG_HEIGHT = 3,
    VELO_IMAGELANG_PNG_DEPTH = 4,
    VELO_IMAGELANG_PNG_COLOR_TYPE = 5,
    VELO_IMAGELANG_PNG_INTERLACE = 6,
    VELO_IMAGELANG_PNG_CHANNELS = 7,
    VELO_IMAGELANG_PNG_BITS = 8,
    VELO_IMAGELANG_PNG_SPACE = 9,
    VELO_IMAGELANG_PNG_NTEXT = 10,
    VELO_IMAGELANG_PNG_NLAYERS = 11,
    VELO_IMAGELANG_PNG_NCABX = 12,
    VELO_IMAGELANG_PNG_CABX_OFF = 13,
    VELO_IMAGELANG_PNG_CABX_LEN = 14,
    VELO_IMAGELANG_PNG_INFO_LEN = 15
};

/** The slots of one layer in `_png_layers`'s vector, after its status and
 *  offset: the payload's offset and length, the format, the space. */
enum { VELO_IMAGELANG_PNG_LAYER_SLOTS = 4 };

/** @brief Store @p n values of @p v into the rank-1 I64 @p dst through its
 *  strides; false (nothing stored) unless it holds at least @p n. */
bool velo_imagelang_put_i64(const velo_tensor_ref_t *dst, const int64_t *v,
                            int64_t n);

/** @brief `_png_info`'s vector of the PNG @p d (@p n bytes) into @p v
 *  (VELO_IMAGELANG_PNG_INFO_LEN slots). */
void velo_imagelang_png_info_of(const unsigned char *d, size_t n, int64_t *v);

/** @brief `_png_meta`: the text blob of @p d (velo_png_meta's form,
 *  malloc'd, NULL with @p st's status set on an error) within @p cap bytes
 *  of decoded values (0 or less: none fit); @p st[0] the status,
 *  @p st[1] the offset, @p st[2] the bytes of every value decoded (a value
 *  a later key replaces included). */
char *velo_imagelang_png_meta_of(const unsigned char *d, size_t n, int64_t cap,
                                 int64_t st[3], size_t *len);

/** @brief `_png_decode8` / `_png_decode16`: decode @p d into the compact
 *  rank-3 @p px of @p bits (8: U8, 16: U16) whose shape is the file's
 *  [H, W, C] with C @p channels (0: the file's); a status, or -1 for a
 *  misuse (nothing written). */
int64_t velo_imagelang_png_decode_into(const unsigned char *d, size_t n,
                                       int64_t channels,
                                       const velo_tensor_ref_t *px, int bits);

/** @brief `_png_encode8` / `_png_encode16`: the PNG of the rank-3 U8 or U16
 *  @p px (malloc'd; NULL with @p st's status set on an error, -1 a
 *  misuse). */
unsigned char *velo_imagelang_png_encode_of(const velo_tensor_ref_t *px,
                                            int64_t space, int64_t level,
                                            const unsigned char *meta,
                                            size_t meta_len, int64_t st[2],
                                            size_t *len);

/** @brief `_png_layer_chunk`: velo_png_layer_chunk of @p name (UTF-8),
 *  @p space and @p payload (malloc'd; NULL with @p st's status set on an
 *  error: st[0] the status, st[1] -1). */
unsigned char *velo_imagelang_png_layer_chunk_of(const unsigned char *name,
                                                 size_t name_len, int64_t space,
                                                 const unsigned char *payload,
                                                 size_t payload_len,
                                                 int64_t st[2], size_t *len);

/** @brief `image._png_layer_chunk(name, space, payload, mut st)`: the
 *  chunk, "" on an error (in @p st). */
struct velo_cgstr *velo_imagelang_png_layer_chunk(velo_arena_t *velo__arena,
                                                  struct velo_cgstr *name,
                                                  int64_t space,
                                                  struct velo_cgstr *payload,
                                                  struct velo_cgarray *st);

/** @brief `image._png_info(data, mut v)`: v's slots filled; the status. */
int64_t velo_imagelang_png_info(struct velo_cgstr *data,
                                struct velo_cgarray *v);
/** @brief `image._png_meta(data, cap, mut st)`: the text blob, "" on an
 *  error (st[0], st[1]); st[2] the decoded bytes. */
struct velo_cgstr *velo_imagelang_png_meta(velo_arena_t *velo__arena,
                                           struct velo_cgstr *data, int64_t cap,
                                           struct velo_cgarray *st);
/** @brief `_png_layers` over the rank-1 I64 @p r (the VM's and the emitted
 *  C's shared body): the names (malloc'd) and @p r filled; NULL with
 *  r[0] -1 for a misuse. */
char *velo_imagelang_png_layers_ref(const unsigned char *d, size_t n,
                                    const velo_tensor_ref_t *r, size_t *len);
/** @brief `image._png_layers(data, mut v)`: the layer names, "" on an error
 *  (in @p v) or a misuse (v[0] -1). */
struct velo_cgstr *velo_imagelang_png_layers(velo_arena_t *velo__arena,
                                             struct velo_cgstr *data,
                                             struct velo_cgarray *v);
/** @brief `image._png_decode8(data, channels, mut px)`: a status. */
int64_t velo_imagelang_png_decode8(struct velo_cgstr *data, int64_t channels,
                                   struct velo_cgarray *px);
/** @brief See velo_imagelang_png_decode8 (16-bit samples). */
int64_t velo_imagelang_png_decode16(struct velo_cgstr *data, int64_t channels,
                                    struct velo_cgarray *px);
/** @brief `image._png_encode8(px, space, level, meta, mut st)`: the PNG, ""
 *  on an error (in @p st). */
struct velo_cgstr *velo_imagelang_png_encode8(velo_arena_t *velo__arena,
                                              struct velo_cgarray *px,
                                              int64_t space, int64_t level,
                                              struct velo_cgstr *meta,
                                              struct velo_cgarray *st);
/** @brief See velo_imagelang_png_encode8 (16-bit samples). */
struct velo_cgstr *velo_imagelang_png_encode16(velo_arena_t *velo__arena,
                                               struct velo_cgarray *px,
                                               int64_t space, int64_t level,
                                               struct velo_cgstr *meta,
                                               struct velo_cgarray *st);

#endif /* VELO_LANG_IMAGELANG_H */
