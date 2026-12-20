/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file closure.h
 * @brief domain.velo function value: ONE record on both backends
 *        (docs/function-values-design.md §3.1).
 *
 * A function value (VELO_LANG_FUNC) is a POINTER to a `struct
 * velo_lang_closure` -- an 8-byte slot everywhere (a local, a list / dict
 * element, a tuple position, a struct field), slot.h's "function value ->
 * its pointer". The record is `{owner, layout, fn, slots[]}`:
 *
 * - @c owner: the object.h prefix (MUST be first) -- the struct pool whose
 *   arena the record was bump-minted into, or NULL for a capture-less
 *   value's STATIC record (one per function-table entry, owned by the
 *   compiled program, never minted).
 * - @c layout: the CAPTURE BLOCK's layout, a struct layout record interned
 *   once per (lambda, resolved capture types) by
 *   velo_lang_capture_layouts_intern (struct.h) -- decl-less, keyed by the
 *   LAMBDA; NULL when the value captures nothing.
 * - @c fn: what the value calls -- the VM's function-table index; natively
 *   the C function pointer (the emitted `velo_cgclosure_<m>` record has the
 *   same three header words, codegen_struct_closure.c emit_fn_typedefs). One
 * 8-byte word on both.
 * - @c slots: the captures, laid out by @c layout (slot.h's codec: a bare
 *   kind its 8-byte payload, a sum / protocol / error-union / ANY capture a
 *   16-byte inline cell), in the capture plan's order. Native reads them
 *   through a typed `struct velo_cgenv_<i>` view over the same bytes.
 *
 * The VM copies the captures' slot(s) verbatim into the callee's leading
 * locals at CALL_VALUE and out of the stack at MAKE_CLOSURE (the capture
 * codec IS the stack's: a bare kind its 8 bytes, a cell its inline pair,
 * by `layout->kinds[i]`). A record
 * lives exactly as long as a struct minted in the same pool: the run's
 * struct arena (a scope that mints one declines its scoped rewind,
 * escape.c's DEC-SP-5 arm for a LAMBDA).
 */
#ifndef VELO_LANG_CLOSURE_H
#define VELO_LANG_CLOSURE_H

#include <stdint.h>

/* Only pointed at here (struct.h owns both), so a closure.h includer pulls
 * no struct / value header weight. */
struct velo_lang_struct_layout;
struct velo_lang_struct_pool;

/** What a function value calls: one 8-byte word on both backends
 *  (DEC-567-1). The VM reads @c index (its function table); native's
 *  emitted record spells the same word as a typed C function pointer. */
typedef union velo_lang_fn {
    int64_t index;        /**< VM: the function-table index. */
    void (*native)(void); /**< Native: the C function (cast to its type). */
} velo_lang_fn_t;

_Static_assert(sizeof(velo_lang_fn_t) == 8,
               "a function value's fn word is one 8-byte word (DEC-567-1)");

/** A function value's record (see the file comment). */
struct velo_lang_closure {
    const void *owner; /**< Minting pool, or NULL (a static record). MUST be
                          first: the shared velo_lang_obj_header prefix
                          (object.h). */
    const struct velo_lang_struct_layout
        *layout;       /**< The capture block's
                          layout; NULL = none. Native
                          spells the same word as the
                          lambda's `struct
                          velo_cgcaplayout` (its
                          crossing copy), NULL for a static or
                          an uncopyable record. */
    velo_lang_fn_t fn; /**< What it calls. */
    int64_t slots[];   /**< `layout->size` bytes of captures. */
};

/**
 * @brief Mint a function value calling function-table entry @p fn_index
 *        whose captures are laid out by @p layout (non-NULL), bump-allocated
 *        in @p pool's arena exactly as a struct of that layout is
 *        (velo_lang_struct_pool_mint): the three header words plus
 *        `layout->size` zeroed bytes. NULL on OOM.
 */
struct velo_lang_closure *
velo_lang_closure_new(struct velo_lang_struct_pool *pool,
                      const struct velo_lang_struct_layout *layout,
                      int64_t fn_index);

/** The STATIC record of a capture-less value calling @p fn_index: owner and
 *  layout NULL. Malloc'd once by the compiler per function-table entry used
 *  as a capture-less value (velo_lang_function_t::value_record); released
 *  with velo_lang_closure_static_free. NULL on OOM. */
struct velo_lang_closure *velo_lang_closure_static_new(int64_t fn_index);

/** Release a record from velo_lang_closure_static_new. NULL-safe. */
void velo_lang_closure_static_free(struct velo_lang_closure *c);

#endif /* VELO_LANG_CLOSURE_H */
