/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file exportvalue.h
 * @brief The GENERIC converter between a VM value (`velo_lang_value_t`) and
 *        an `@export` C MIRROR, driven by the generated shape tables
 *        (docs/export-structured-design.md §4, DEC-X-9 option b).
 *
 * A `--emit-lib` unit's header declares, beside every mirror, a read-only
 * SHAPE TABLE (`velo_export_shape_t` / `velo_export_sum_t`, cgexport.h): the
 * mirror's fields as KINDS and OFFSETS, pinned with `offsetof`/`sizeof` on the
 * mirror itself. The VM's struct value (`velo_lang_struct`: `fields[i]`, tagged
 * with its STRUCT_DECL) and the mirror are both POSITIONAL images of the same
 * declaration, so this file can walk the two in lockstep — field i of the value
 * is `fields[i]` of the shape — knowing only kinds, never which fields `Binary`
 * has. That is what lets `astvalue.c` stay the ONE copy of how a
 * `velo_ast_node_t` maps to the curated `ast` structs while a
 * velo-written compiler pass, compiled to C, receives and returns the same
 * values through its C mirror: reflect into a VM value (astvalue.c), convert
 * here, call the pass, convert back, reify (astvalue.c). No per-kind C beyond
 * astvalue.c exists, so nothing can drift from it. The `velo_astexport_*`
 * wrappers in astvalue.h are exactly that composition.
 *
 * TWO DIRECTIONS, ONE WALK EACH:
 * - TO a mirror (@ref velo_exportvalue_to_mirror / @ref
 *   velo_exportvalue_to_mirror_sum): the value is deep-copied into a
 *   caller-owned `velo_export_arena_t` (strings NUL-terminated through
 *   velo_export_str_copy, list arrays and struct nodes arena-allocated) — the
 *   same ownership rule every export return obeys (cgexport.h rule 2), so a
 *   mirror built here is indistinguishable from one an export returned.
 * - FROM a mirror (@ref velo_exportvalue_from_mirror / @ref
 *   velo_exportvalue_from_mirror_sum): the value is minted into the caller's
 *   VM pools (struct / list / string), tagged with the STRUCT_DECL the shape
 *   RESOLVES to (below), so a value built here reifies exactly as one reflect
 *   built — the pools are the caller's scratch and outlive nothing the caller
 *   does not keep.
 *
 * HOW A SHAPE MEETS A DECLARATION. A shape names its velo type (`Point`,
 * `ast.Binary`); the ctx is given the candidate STRUCT_DECL nodes the VM
 * values are tagged with (for the curated set, `velo_astvalue_decls_t`'s
 * array), and a shape resolves ONCE per ctx to the candidate whose name
 * matches the part after the last dot — exactly the by-name resolution
 * `velo_astvalue_decls_collect` already performs, and for the same reason: the
 * unit was compiled from ITS program, the value lives in the compiler's, and
 * the name is the only thing they share. No match, or two (two candidates
 * sharing a bare name — a set a caller must not hand this converter), is a
 * reported refusal, never a guess. A sum's variant is found the same way: the
 * VM value's own decl against the resolved variant shapes, in tag order.
 *
 * WHAT CROSSES INTACT: SHARING AND CYCLES, through a per-call identity map
 * keyed on the struct node (the VM `velo_lang_struct *` going out, the mirror
 * pointer coming in) — a node reachable twice is one node on the other side
 * and a cycle terminates, as the generated converters guarantee at the export
 * boundary (cgexport.h rule 1). A list's own identity is not preserved, as
 * there (a by-value mirror). A sum value is never mapped; its PAYLOAD struct
 * is.
 *
 * WHAT IS REFUSED, by name in @ref velo_exportvalue_ctx_t::err: a value whose
 * kind does not fit the field's (a str where an int was declared — the drift
 * class, since a checked program cannot produce it), a struct value tagged
 * with a declaration other than the shape's, a shape whose field count differs
 * from the value's, a mirror string with `len < 0` or `bytes == NULL && len >
 * 0`, a mirror list with `len < 0` or `items == NULL && len > 0`, a sum tag
 * outside the enum (whatever the payload), an enum ordinal the declaration
 * does not have (as a field or a list element — the generated in-converter's
 * `enum_ok` rule, read from the table's `velo_export_enum_t`), a
 * shape whose field count or field NAMES differ from the declaration it
 * resolves to (a library compiled against an older declaration), and a
 * struct nesting deeper than @ref VELO_EXPORTVALUE_MAX_DEPTH (one count per
 * struct level; a sum or a list adds none — a list's elements are walked
 * iteratively). A NULL struct pointer, a tag of 0 and a NULL payload under a
 * KNOWN tag are None in both directions, never errors (the payload
 * is the test).
 *
 * `Opaque.handle` needs nothing here: it is an `int` field, and
 * the registry it indexes stays in the `velo_astvalue_ctx_t` that reflected
 * it — velo may carry a handle through a pass but never dereference one.
 */
#ifndef VELO_LANG_EXPORTVALUE_H
#define VELO_LANG_EXPORTVALUE_H

#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/ast.h"      /* velo_ast_node_t: the candidate decls */
#include "velo/lang/cgexport.h" /* velo_export_shape_t / _sum_t / _arena_t */
#include "velo/lang/value.h" /* velo_lang_value_t, VELO_LANG_EVAL_ERROR_MAX */

struct velo_lang_struct_layouts; /* velo/lang/struct.h: the layout table */

struct velo_lang_struct_pool;
struct velo_lang_list_pool;
struct velo_lang_string_pool;

/** The deepest STRUCT nesting either direction walks before refusing: one
 *  count per struct level — a sum or a list adds none (a sum's variant IS a
 *  struct level; a list's elements are walked iteratively). astvalue's own
 *  reify bound is 200 EXPRESSION levels, each one struct here, so this is
 *  comfortably wider and the bridge never refuses what reify accepts. */
#define VELO_EXPORTVALUE_MAX_DEPTH 1024

/** One slot of the per-call identity map: a source node and its copy. A ctx
 *  INTERNAL, public only because the ctx is a complete type. */
typedef struct velo_exportvalue_entry {
    const void *key;
    void *val;
} velo_exportvalue_entry_t;

/** A resolved shape: which candidate STRUCT_DECL it names (validated row for
 *  row against the declaration when cached). A ctx internal, like the entry. */
typedef struct velo_exportvalue_bind {
    const velo_export_shape_t *shape;
    const velo_ast_node_t *decl;
} velo_exportvalue_bind_t;

/**
 * @brief One conversion SESSION: the candidate declarations shapes resolve
 *        against, the VM pools a mirror is read INTO, the resolution cache,
 *        and the per-call identity map. Zero-cost to keep across many calls
 *        (the cache is what makes the by-name resolution a one-time cost).
 *
 * Every pointer is BORROWED: the declarations (and the program they belong
 * to) and the pools must outlive the ctx and every value it minted.
 */
typedef struct velo_exportvalue_ctx {
    const velo_ast_node_t *const *decls; /**< Candidate STRUCT_DECLs (a NULL
                                          *   entry is skipped). */
    size_t ndecls;
    /** Where a FROM-mirror struct's layout comes from: the
     *  table that interned a layout for every decl in @c decls a mirror can
     *  resolve to (velo_lang_struct_layouts_find by decl) -- the macro
     *  layer's velo_astvalue_decls_t::layouts, today's one FROM-mirror user.
     *  Borrowed; may be NULL for a ctx that only ever converts TO a mirror. */
    const struct velo_lang_struct_layouts *layouts;
    struct velo_lang_struct_pool *spool; /**< Where FROM-mirror structs mint. */
    struct velo_lang_list_pool *lpool;   /**< … lists. */
    struct velo_lang_string_pool *strpool; /**< … strings. */
    velo_exportvalue_bind_t *bound;        /**< Owned; the resolution cache. */
    size_t nbound;
    size_t bound_cap;
    velo_exportvalue_entry_t *seen; /**< Owned; the identity map's slots. */
    size_t seen_cap;                /**< A power of two, or 0. */
    size_t seen_count;
    size_t depth; /**< Current nesting, against VELO_EXPORTVALUE_MAX_DEPTH. */
    /** The refusal's message after a false return (empty after a true one):
     *  the field path (`ast.Binary.lhs`) and what was wrong. */
    char err[VELO_LANG_EVAL_ERROR_MAX];
} velo_exportvalue_ctx_t;

/**
 * @brief Initialise @p ctx over the @p ndecls candidate declarations at
 *        @p decls (borrowed; NULL entries are tolerated and skipped), the
 *        @p layouts table a FROM-mirror struct is stamped from (the layout
 *        interned for the decl a mirror resolves to) and the three pools
 *        FROM-mirror values are minted into (the table and any pool may be
 *        NULL for a ctx that only ever converts TO a mirror).
 */
void velo_exportvalue_ctx_init(velo_exportvalue_ctx_t *ctx,
                               const velo_ast_node_t *const *decls,
                               size_t ndecls,
                               const struct velo_lang_struct_layouts *layouts,
                               struct velo_lang_struct_pool *spool,
                               struct velo_lang_list_pool *lpool,
                               struct velo_lang_string_pool *strpool);

/** @brief Release @p ctx's own storage (never a pool, a decl or a mirror).
 *         NULL-safe. */
void velo_exportvalue_ctx_fini(velo_exportvalue_ctx_t *ctx);

/**
 * @brief Deep-copy the struct value @p value (a `velo_lang_struct` tagged with
 *        the declaration @p shape resolves to, or None) into @p arena as a
 *        mirror of @p shape, writing the mirror's pointer to @p out (NULL for
 *        None).
 *
 * @p value is a STRUCT-kinded view: its payload is the struct pointer (NULL
 * for None), read by that kind and never by the cell's tag.
 * Every field is read by its layout's static kind, every list element by its
 * list's stamp; only a cell-kinded slot (a sum, or the ANY of an untyped
 * layout) consults its cell's tag.
 *
 * @return false on a refusal (see the file comment; @p ctx->err names it) or
 *         an allocation failure — @p arena may then hold a partial copy, which
 *         the caller discards with velo_export_arena_reset exactly as the
 *         export wrappers rewind theirs (cgexport.h rule 3); @p *out is NULL.
 */
bool velo_exportvalue_to_mirror(velo_exportvalue_ctx_t *ctx,
                                const velo_export_shape_t *shape,
                                velo_lang_cell_t value,
                                velo_export_arena_t *arena, void **out);

/**
 * @brief The sum twin of @ref velo_exportvalue_to_mirror: @p value (a variant
 *        struct value, or None) becomes the by-value tagged union at @p out
 *        (`sum->size` bytes the caller owns — a `struct <stem>_X`), its tag
 *        the variant's PUBLIC 1-based order, its payload in @p arena. None
 *        writes the zero value `{NONE, {NULL}}`. @p value is a SUM cell
 *        whose payload is the variant struct (NULL: None; the payload is the
 *        test, DEC-LG-7).
 */
bool velo_exportvalue_to_mirror_sum(velo_exportvalue_ctx_t *ctx,
                                    const velo_export_sum_t *sum,
                                    velo_lang_cell_t value,
                                    velo_export_arena_t *arena, void *out);

/**
 * @brief Read the mirror of @p shape at @p mirror (NULL = None) into a VM
 *        struct value minted in @p ctx's pools, tagged with the declaration
 *        @p shape resolves to. Nothing in the mirror is retained — strings
 *        are copied into the string pool.
 *
 * @return false on a refusal or allocation failure (@p ctx->err names a
 *         refusal); @p *out is then None.
 */
bool velo_exportvalue_from_mirror(velo_exportvalue_ctx_t *ctx,
                                  const velo_export_shape_t *shape,
                                  const void *mirror, velo_lang_cell_t *out);

/**
 * @brief The sum twin of @ref velo_exportvalue_from_mirror: the tagged union
 *        at @p mirror (a `struct <stem>_X`, never NULL) becomes the variant's
 *        struct value, or None for tag 0 / a NULL payload.
 */
bool velo_exportvalue_from_mirror_sum(velo_exportvalue_ctx_t *ctx,
                                      const velo_export_sum_t *sum,
                                      const void *mirror,
                                      velo_lang_cell_t *out);

#endif /* VELO_LANG_EXPORTVALUE_H */
