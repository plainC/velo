/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file struct.h
 * @brief domain.velo struct instances + the per-run object pool.
 *
 * Internal to the lang layer, used by the bytecode VM. A
 * struct instance is native's member layout verbatim: one
 * 8-byte slot per bare field, a 16-byte inline cell per sum/protocol/
 * error-union/ANY field, in declaration order at the offsets its LAYOUT
 * names — the type checker resolves every `p.field` to an index, so the
 * runtime object needs no field names. It is a heap object owned by a pool;
 * struct *values*
 * (@ref VELO_LANG_STRUCT) only borrow the pointer, so the pool is freed once at
 * the end of a run without per-value reference counting. Fields are mutable
 * within a task; a struct does not cross a task boundary in this phase (so
 * there is no aliasing across pools). Completes the opaque
 * @c struct velo_lang_struct forward-declared in value.h.
 */
#ifndef VELO_LANG_STRUCT_H
#define VELO_LANG_STRUCT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/slot.h" /* the inline-cell codec (velo_lang_struct_get) */
#include "velo/lang/type.h" /* velo_lang_type_kind_t (a layout kind) */
#include "velo/lang/value.h"

/* The struct's AST declaration (velo_ast_node.h); a borrowed type tag. */
struct velo_ast_node;

/** The most type parameters a generic struct takes (`Box[T]`, `Pair[K, V]`):
 *  the checker records an instantiation's arguments in the STRUCT type's
 *  `elem` (param 0) and `key` (param 1) slots (velo/lang/type.h), so a
 *  layout's instantiation is at most this many resolved types. */
#define VELO_LANG_STRUCT_MAX_TPARAMS 2

/**
 * @brief A struct object's LAYOUT descriptor (DEC-560-1/-2;
 *        docs/vm-native-structs-design.md §4.1-4.2): the "field index ->
 *        static kind -> byte offset" table, interned ONCE per (declaration,
 *        instantiation) and pointed at by every object minted for it.
 *
 * The body is laid out by it (S3): field i is the 8 bytes (a bare kind) or
 * the 16-byte inline {tag, obj} cell (a cell kind) at `slots + offsets[i]`,
 * decoded by `kinds[i]` (slot.h's codec: velo_lang_slot_value / _of for a
 * bare field, velo_lang_cell_load_inline / _store_inline for a cell). The
 * descriptor also carries the declaration and the field count
 * (velo_lang_struct_decl / _nfields read them here), the STATIC kind per field,
 * which the Debug store check (velo_lang_struct_check_store) and the
 * GET_FIELD/SET_FIELD site cross-check (velo_lang_struct_check_site) read, and
 * each field's RESOLVED static type (@c ftypes: what the VM's deep copy walks).
 * A layout is owned by the table that interned it (velo_lang_struct_layouts_t)
 * and borrowed by every object and chunk that names it; the table outlives
 * every value a run makes.
 */
typedef struct velo_lang_struct_layout {
    /** The STRUCT_DECL (MATCH_TYPE, dispatch, render), or NULL for a
     *  decl-less layout (velo_lang_struct_layouts_cells: a unit test's; a
     *  function value's CAPTURE BLOCK, @c lambda set). */
    const struct velo_ast_node *decl;
    /** The LAMBDA a CAPTURE-BLOCK layout was interned for
     *  (velo_lang_capture_layouts_intern, closure.h), else
     *  NULL. Such a layout is decl-less and lays out a function value's
     *  captures, never a struct: it is never handed to velo_lang_struct_new,
     *  and no reader of @c decl (MATCH_TYPE, dispatch, render, the deep
     *  copy's struct arm) ever sees it -- a closure is a FUNC value, which
     *  none of them dispatches on. */
    const struct velo_ast_node *lambda;
    /** The GENERATOR a FRAME layout was interned for
     *  (velo_lang_frame_layouts_intern), else NULL: decl-less
     *  like a capture block, never handed to velo_lang_struct_new, and read
     *  by no type-directed walker (its @c kinds may hold a VM-only slot
     *  kind). */
    const struct velo_ast_node *frame;
    /** The RESOLVED type argument per type parameter of a generic @c decl
     *  (param order), borrowed from the checker's type arena -- valid only
     *  while that arena is alive (velo_lang_run_vm keeps it across the run;
     *  S3's deepcopy reads them at run time); NULL entries /
     *  `ntargs == 0` for a non-generic decl, an untyped layout. A NULL entry of
     * a generic decl is an UNRESOLVED parameter: its fields are VELO_LT_VAR
     * cells. */
    const struct velo_lang_type *targs[VELO_LANG_STRUCT_MAX_TPARAMS];
    uint8_t ntargs;
    /** True when @c kinds are static (the decl's FIELD rtypes: the
     *  compiler's layouts; the caller's resolved kinds: the macro layer's
     *  `ast` layouts, _intern_kinds); false for the decl-less
     *  UNTYPED layout (every kind VELO_LT_ANY, a unit test's). The layout
     *  census (velo_lang_struct_layout_nvar) only counts typed layouts. */
    bool typed;
    uint32_t nfields;
    /** Bytes of the object's slots[]: 8 per bare field, 16 per cell field,
     *  rounded up to @c align (C rounds a record's size to its alignment;
     *  an `@align[64]` two-int struct is 64, as native's `sizeof`). */
    uint32_t size;
    /** The slots' alignment: 8 (every slot is an 8-byte word), or the
     *  decl's `@align[N]` when that is stricter -- native's `_Alignas(N)` on
     *  member 0 (codegen_struct.c). velo_lang_struct_new hands every object
     *  out with `slots` on this boundary. */
    uint32_t align;
    /** Every field a bare 8-byte SCALAR (int/float/bool/char/enum): the body
     *  is a plain run of values a crossing copies with one memcpy.
     *  Set once by the builder; read ONLY through
     *  velo_lang_struct_layout_memcpyable. */
    bool all_scalar;
    /** nfields: the STATIC kind per field by slot.h's rule
     *  (velo_lang_slot_kind_of_type over the FIELD's rtype, a type parameter
     *  substituted by @c targs; VELO_LT_ANY when unrecorded, VELO_LT_VAR when
     *  the parameter is unresolved -- both cells, always correct). */
    const velo_lang_type_kind_t *kinds;
    /** nfields: the byte offset of field i in the object's slots[]. */
    const uint32_t *offsets;
    /** nfields: field i's RESOLVED static type -- the FIELD rtype with the
     *  decl's type parameters substituted by @c targs (`T` -> the argument
     *  itself, `List[T]` -> a layout-owned `List[<arg>]` node); NULL when it
     *  cannot be named (an untyped layout, an
     *  unresolved parameter, a parameter inside a tuple's position vector).
     *  The VM's deep copy walks a field by it (vm_cow.inc lang_value_deepcopy),
     * a NULL falling back to the value's own tag. Borrows the checker's type
     *  arena like @c targs. */
    const struct velo_lang_type *const *ftypes;
    /** The substituted type nodes @c ftypes points into (a `List[T]` field's
     *  `List[int]`), owned by the layout, freed with the table. */
    struct velo_lang_type **owned_types;
    uint32_t nowned_types;
} velo_lang_struct_layout_t;

/**
 * @brief An INTERN TABLE of layouts: one per distinct (decl, instantiation)
 *        it was asked for, each allocated once and never moved (objects and
 *        chunks hold its pointer). Zero-initialise; release with
 *        velo_lang_struct_layouts_free. Owned by the compiled program
 *        (velo_lang_program_t::layouts), by the macro layer's curated decls
 *        (velo_astvalue_decls_t) and by a unit test that mints by hand.
 */
typedef struct velo_lang_struct_layouts {
    velo_lang_struct_layout_t **items;
    size_t count;
    size_t cap;
} velo_lang_struct_layouts_t;

/**
 * @brief The TYPED layout of @p decl (a STRUCT_DECL) instantiated at the
 *        @p ntargs resolved type arguments @p targs (NULL / 0 for a
 *        non-generic decl), interned in @p tab: kinds from the decl's FIELD
 *        rtypes (velo_lang_slot_kind_of_type), a field whose rtype names type
 *        parameter j taking `targs[j]`'s kind (VELO_LT_VAR, a cell, when that
 *        entry is NULL), a NULL rtype VELO_LT_ANY. Two requests with the same
 *        decl and structurally equal arguments (velo_lang_type_eq) share one
 *        layout. Reads the FIELD rtypes, so the decl's recorded types MUST be
 *        alive (the compiler's, never the macro layer's `ast` decls: those
 *        take _intern_kinds). NULL on OOM.
 */
const velo_lang_struct_layout_t *velo_lang_struct_layouts_intern(
    velo_lang_struct_layouts_t *tab, const struct velo_ast_node *decl,
    const struct velo_lang_type *const *targs, size_t ntargs);

/**
 * @brief The TYPED layout of non-generic @p decl (a STRUCT_DECL) whose
 *        `items.count` field kinds the CALLER resolved (@p kinds, one per
 *        field, slot.h's kinds), interned in @p tab -- no rtype is read and
 *        @c ftypes is all NULL (the deep copy dispatches each field on its
 *        bare kind). The macro layer's `ast` layouts (docs/vm-debox-design.md
 * §R10): its decls' FIELD rtypes are not reliable when it collects them (freed
 * under `--ast-roundtrip`; never recorded for an unchecked
 * load), so astvalue.c resolves the kinds from the annotations. Two requests
 *        with the same decl and kinds share one layout. NULL on OOM.
 */
const velo_lang_struct_layout_t *
velo_lang_struct_layouts_intern_kinds(velo_lang_struct_layouts_t *tab,
                                      const struct velo_ast_node *decl,
                                      const velo_lang_type_kind_t *kinds);

/**
 * @brief The DECL-LESS all-cell layout of @p nfields fields interned in
 *        @p tab (a unit test minting by hand; nothing in a VM run mints
 *        without a decl). NULL on OOM.
 */
const velo_lang_struct_layout_t *
velo_lang_struct_layouts_cells(velo_lang_struct_layouts_t *tab, size_t nfields);

/**
 * @brief The CAPTURE-BLOCK layout of LAMBDA @p lambda whose @p ncaps (> 0)
 *        captures have the RESOLVED static types @p types (the capture plan's
 *        order; a NULL entry is unrecorded, an ANY cell), interned in @p tab
 *        (docs/function-values-design.md §3.1): decl-less,
 *        typed, kinds by slot.h's rule (velo_lang_slot_kind_of_type), laid
 *        out like a struct body (8 bytes a bare capture, 16 a cell). Keyed by
 *        (lambda, types). The INTERNER would give a lambda compiled under two
 *        generic bindings one layout each, but the VM keeps ONE
 *        capture_layout per function-table slot, and that slot is per LAMBDA
 *        node (compile_lambda), so a second binding would overwrite it -- as
 *        it would the slot's body chunk. Unreachable today (front-end
 *        monomorphization clones every generic task, so a clone's lambdas
 *        are distinct nodes). @p types is borrowed like a struct layout's
 *        @c ftypes (the checker's arena). NULL on OOM.
 */
const velo_lang_struct_layout_t *velo_lang_capture_layouts_intern(
    velo_lang_struct_layouts_t *tab, const struct velo_ast_node *lambda,
    const struct velo_lang_type *const *types, size_t ncaps);

/**
 * @brief The FRAME layout of GENERATOR @p gen (its task/method decl) whose
 *        frame's @p nrows local rows have the VM slot kinds @p row_kinds
 *        (bytecode.h's velo_vm_kind_t, chunk order), interned in @p tab
 *        (docs/generators-design.md §4.6): what the VM's
 *        generator record holds. Decl-less (@c frame set), typed, one field
 *        per row -- a CELL row and the HI twin after it are ONE 16-byte
 *        field (slot.h's inline pair), every other row 8 bytes -- so its
 *        `size` is the frame's @p nrows slots. A row the VM alone names (a
 *        delegation handle, VELO_VM_KIND_GEN) keeps that code in @c kinds,
 *        outside velo_lang_type_kind_t's range: no type-directed reader (the
 *        deep copy, the store check, render) is ever handed a frame layout.
 *        Keyed by (@p gen, the rows): the compiler compiles one decl once
 *        per generic instantiation. NULL on OOM, or when a HI row does not
 *        follow a cell row (a malformed table).
 */
const velo_lang_struct_layout_t *
velo_lang_frame_layouts_intern(velo_lang_struct_layouts_t *tab,
                               const struct velo_ast_node *gen,
                               const uint8_t *row_kinds, size_t nrows);

/** The layout @p tab already holds for the non-generic @p decl (interned by
 *  _intern(tab, decl, NULL, 0) or _intern_kinds), or NULL: how a site that
 *  mints BY DECL -- the VM's native error structs, `@extern` struct returns,
 *  the `@export` bridge -- finds the layout the program interned eagerly. */
const velo_lang_struct_layout_t *
velo_lang_struct_layouts_find(const velo_lang_struct_layouts_t *tab,
                              const struct velo_ast_node *decl);

/** Free every layout in @p tab and its array, then reset it. NULL-safe. Every
 *  object stamped with one of them must be gone. */
void velo_lang_struct_layouts_free(velo_lang_struct_layouts_t *tab);

/**
 * @brief Whether a struct of @p layout may be COPIED as one memcpy of its
 *        `layout->size` slot bytes (design §5.1 item 4): every
 *        field a bare 8-byte SCALAR kind -- int, float (its IEEE bits), bool
 *        (0/1), char, enum -- so the body owns nothing and points at nothing.
 *        False for a pointer field (str, bytes, list, dict, nested struct, ...:
 *        the copy must recurse into its pointee), a CELL field (sum, protocol,
 *        error union, ANY/VAR: the pair may hold an object) and an UNTYPED
 *        layout (every kind ANY). Computed once per layout when it is
 *        interned.
 *
 * Readers (the one today; it keeps its per-field walk for a false answer):
 *  - vm_cow.inc lang_value_deepcopy, the STRUCT arm: every VM crossing copy --
 *    spawn arguments and results, channel sends and receives, a dict/list
 *    element, a CoW copy -- of a memcpy-able struct is one memcpy of the
 *    slots.
 *
 * NOT a reader: exportvalue.c's mirror walk. Its only VM-side callers are
 * the macro layer's `ast` structs, whose layouts are UNTYPED (and whose
 * fields are str/list/sum), so a memcpy arm there could never run; it is
 * added, with a pin, when a typed struct first crosses the `@export` bridge
 * from the VM -- and it needs a shape check beside this predicate: a mirror
 * member may be narrower than 8 bytes (`f->size`, ev_read_int /
 * ev_write_int) or sit at another offset.
 */
static inline bool
velo_lang_struct_layout_memcpyable(const velo_lang_struct_layout_t *layout)
{
    return layout->all_scalar;
}

/** How many of @p layout's fields are UNRESOLVED type-parameter cells
 *  (VELO_LT_VAR): the LAYOUT CENSUS figure (design §6 risk 2). 0 for an
 *  untyped layout. A checked program's constructor stamps read 0 -- a
 *  non-zero stamp is a mint site handed the decl's generic layout instead of
 *  the instantiation's (plant A). */
uint32_t velo_lang_struct_layout_nvar(const velo_lang_struct_layout_t *layout);

/**
 * A struct instance: its fields (in declaration order) + a type tag (its AST
 * declaration) so its type can be recovered at runtime — used by typed
 * exception matching (`except SomeStruct`).
 *
 * READ AND WRITE IT THROUGH THE ACCESSORS BELOW ONLY (velo_lang_struct_get /
 * _set / _nfields / _decl / _layout_of). The body is native's
 * member layout (S3, DEC-560-1 (a) / -3 (a)): ONE block of the two
 * header words plus `layout->size` bytes of slots (bump-minted in the
 * pool's arena since S4, `slots` on `layout->align`), field i at
 * `layout->offsets[i]` decoded by `layout->kinds[i]` -- a bare field its
 * 8-byte payload (an int its value, a float its IEEE bits, a bool 0/1, a
 * heap object its pointer, a struct its pointer with 0 = None), a cell field
 * its 16-byte {tag, obj} pair IN PLACE, copied out on every load and
 * overwritten whole on every store (nothing aliases it). A fresh body is
 * all zero, which is every field's None / zero value.
 */
struct velo_lang_struct {
    const void *owner; /**< Minting pool (ownership/lifetime domain); see
                          velo_lang_list::owner. MUST be first: the shared
                          velo_lang_obj_header prefix (object.h). */
    const velo_lang_struct_layout_t *layout; /**< Borrowed; never NULL. The
                                                decl, the field count and
                                                the body's shape live here
                                                (S2/S3). */
    int64_t slots[]; /**< `layout->size` bytes: native's members, verbatim
                        (`layout->align`-aligned; an inline cell spans
                        two). Reached only
                        through struct_slot_at below. */
};

/** The address of field @p i's slot in @p s (its 8-byte payload, or the
 *  first word of its inline cell). The one place the offsets table is read
 *  for an object. */
static inline int64_t *
velo_lang_struct_slot_at(struct velo_lang_struct *s, size_t i)
{
    return (int64_t *)((char *)s->slots + s->layout->offsets[i]);
}

/** The field count of @p s. */
static inline size_t
velo_lang_struct_nfields(const struct velo_lang_struct *s)
{
    return s->layout->nfields;
}

/** The STRUCT_DECL @p s was minted for (borrowed), or NULL for a decl-less
 *  struct (a unit test's). */
static inline const struct velo_ast_node *
velo_lang_struct_decl(const struct velo_lang_struct *s)
{
    return s->layout->decl;
}

/** The layout @p s was minted with (borrowed; never NULL). */
static inline const velo_lang_struct_layout_t *
velo_lang_struct_layout_of(const struct velo_lang_struct *s)
{
    return s->layout;
}

/** BARE field @p i of @p s (`i < nfields`, the caller's bound: the checker
 *  resolved the index), rebuilt from its slot by the layout's static kind
 *  (slot.h; a Debug build aborts on a cell field: read it with
 *  velo_lang_struct_get_cell). */
static inline velo_lang_value_t
velo_lang_struct_get(const struct velo_lang_struct *s, size_t i)
{
    return velo_lang_slot_value(
        *velo_lang_struct_slot_at((struct velo_lang_struct *)s, i),
        s->layout->kinds[i]);
}

/** Field @p i of @p s as a CELL, whatever its kind: a cell field's inline
 *  pair copied out, a bare field's value widened by the layout's kind. */
static inline velo_lang_cell_t
velo_lang_struct_get_cell(const struct velo_lang_struct *s, size_t i)
{
    const int64_t *at =
        velo_lang_struct_slot_at((struct velo_lang_struct *)s, i);
    velo_lang_type_kind_t k = s->layout->kinds[i];
    return velo_lang_slot_is_cell(k) ? velo_lang_cell_load_inline(at)
                                     : velo_lang_cell_of_slot(*at, k);
}

#ifndef NDEBUG
/**
 * @brief DEBUG ONLY: abort, naming the field, its static kind and the tag,
 *        when cell @p c may not be stored as BARE field @p i of @p s --
 *        slot.h's velo_lang_slot_admits over the layout's `kinds[i]`. Every
 *        cell store into a bare field (velo_lang_struct_set_cell) runs it
 *        (§6 risk 1; a bare value has no
 *        tag, so only a cell's is checked). An untyped layout's ANY kinds
 *        take the cell whole.
 */
void velo_lang_struct_check_store(const struct velo_lang_struct *s, size_t i,
                                  velo_lang_cell_t c);

/**
 * @brief DEBUG ONLY: the GET_FIELD/SET_FIELD site cross-check (DEC-560-2
 *        (c)): abort when the SITE's static kind @p site_kind (what the
 *        checker recorded for the `p.f` expression, packed into the opcode's
 *        arg) and the OBJECT's layout kind for field @p i are two DIFFERENT
 *        bare kinds. A cell kind on either side (ANY/VAR: an untyped layout,
 *        an `@extern` handle, an unresolved parameter) is admitted --
 *        the load by the object's layout is correct either way. The object's
 *        layout is the source; this is how a mis-stamped layout is caught
 *        before it is garbage after S3.
 */
void velo_lang_struct_check_site(const struct velo_lang_struct *s, size_t i,
                                 velo_lang_type_kind_t site_kind);
#endif

/** Store bare @p value as BARE field @p i of @p s (`i < nfields`): its
 *  payload by the layout's static kind (a Debug build aborts on a cell
 *  field). Never allocates. */
static inline void
velo_lang_struct_set(struct velo_lang_struct *s, size_t i,
                     velo_lang_value_t value)
{
    *velo_lang_struct_slot_at(s, i) =
        velo_lang_slot_of(s->layout->kinds[i], value);
}

/** Store cell @p c as field @p i of @p s, whatever its kind: a cell field's
 *  pair overwritten in place, a bare field's slot the cell's payload
 *  narrowed by the layout's kind (a Debug build aborts on a tag the kind does
 *  not admit). Never allocates. */
static inline void
velo_lang_struct_set_cell(struct velo_lang_struct *s, size_t i,
                          velo_lang_cell_t c)
{
    int64_t *at = velo_lang_struct_slot_at(s, i);
    velo_lang_type_kind_t k = s->layout->kinds[i];
    if (velo_lang_slot_is_cell(k)) {
        velo_lang_cell_store_inline(at, c);
        return;
    }
#ifndef NDEBUG
    velo_lang_struct_check_store(s, i, c);
#endif
    *at = velo_lang_cell_narrow_slot(c, k);
}

/** One chunk of a struct pool's arena (struct.c): a bump region of @c size
 *  bytes starting at pool POSITION @c base. Chunks are chained in minting
 *  order and KEPT across a rewind (a warmed loop mallocs nothing). */
typedef struct velo_lang_struct_chunk velo_lang_struct_chunk_t;

/**
 * @brief Owns every struct instance created during one run: a mark/rewind
 *        ARENA the bodies are bump-minted into (DEC-560-4
 *        (b); docs/vm-native-structs-design.md §4.4) -- no per-object
 *        allocation, chunk header or pointer slot, so a `Point` costs its 32
 *        bytes. Zero-initialise; release with velo_lang_struct_pool_free.
 *
 * @c count is the pool's POSITION: the bytes minted so far, counted across
 * the chunk chain (a chunk's unused tail is skipped, not reused), monotone
 * between rewinds. It is what a scope mark reads (velo/lang/scope_mark.h:
 * "a mark is a `count` read earlier from the same pool") -- a byte
 * position, not an object count, so a rewind is O(1) and needs no
 * per-object index. @c cap is the bytes reserved by the chain (kept by a
 * rewind, like every pool's cap).
 */
typedef struct velo_lang_struct_pool {
    velo_lang_struct_chunk_t *first;   /**< head of the chain (minting order) */
    velo_lang_struct_chunk_t *current; /**< the chunk the bump is in */
    size_t count;                      /**< the position (see above) */
    size_t cap;                        /**< bytes reserved by the chain */
    /** A chunk BEFORE @c current with room left, which only a per-call
     *  pool fills (velo_lang_struct_new_lent): in a pool an adoption joins,
     *  its current chunk's room at the adoption, forgotten by a rewind to
     *  a mark in it or before it; in a per-call pool, the joined pool's at
     *  the call's entry (velo_lang_struct_pool_lend), before every mark the
     *  call takes. Never minted into through its own pool. */
    velo_lang_struct_chunk_t *behind;
} velo_lang_struct_pool_t;

/**
 * @brief The ONE bump of @p pool's arena: @p hdr header bytes followed by a
 *        @p size-byte body whose first byte sits on an @p align boundary
 *        (a power of two), all zeroed; returns the HEADER's address, or NULL
 *        on allocation failure. velo_lang_struct_new mints a struct through
 *        it (two header words), velo_lang_closure_new a function value's
 *        record (three, closure.h) -- one arena, one mark/rewind position,
 *        so a scope mark covers both alike.
 */
void *velo_lang_struct_pool_mint(velo_lang_struct_pool_t *pool, size_t hdr,
                                 size_t size, size_t align);

/**
 * @brief Mint a struct of @p layout (never NULL: a Debug build aborts on
 *        NULL -- a mint site that forgot its stamp; the layout names the decl,
 *        the field count and the body's size) into @p pool's arena: the two
 *        header words plus `layout->size` bytes, all zero (every field None /
 *        its kind's zero), with `slots` on a `layout->align` boundary.
 *        Returns NULL on allocation failure.
 */
struct velo_lang_struct *
velo_lang_struct_new(velo_lang_struct_pool_t *pool,
                     const velo_lang_struct_layout_t *layout);

/**
 * @brief velo_lang_struct_new for a per-call pool: the chunk @p pool's
 *        @c behind names (velo_lang_struct_pool_lend) is filled first, so a
 *        call that keeps a few structs adopts nothing; else @p pool's own
 *        chunks. A struct there is reclaimed with that chunk, by a rewind
 *        of the joined pool to a mark taken before the call (as an adopted
 *        one would be) or before the chunk; a later mark keeps it longer.
 */
struct velo_lang_struct *
velo_lang_struct_new_lent(velo_lang_struct_pool_t *pool,
                          const velo_lang_struct_layout_t *layout);

/**
 * @brief Per-call pool @p pool fills @p from's chunk behind from now on
 *        (none when @p from is NULL). Called at the call's ENTRY, before it
 *        takes any mark of @p from: what it keeps there then lies before
 *        every such mark, so no rewind inside the call reclaims it.
 */
static inline void
velo_lang_struct_pool_lend(velo_lang_struct_pool_t *pool,
                           const velo_lang_struct_pool_t *from)
{
    pool->behind = from != NULL ? from->behind : NULL;
}

/**
 * @brief Free every chunk of @p pool, then reset it (every struct it
 *        minted is gone). NULL-safe.
 */
void velo_lang_struct_pool_free(velo_lang_struct_pool_t *pool);

/**
 * @brief Reclaim every struct minted at or after position @p mark (pool
 *        positions `[mark, count)`) and set `count = mark`; the chunks and
 *        @c cap are KEPT (the next mints reuse them). NULL-safe; a no-op
 *        when `mark >= count`. Under ASan the reclaimed bytes are poisoned
 *        (velo/arena.h's VELO_ARENA_POISON), so a read through a struct the
 *        rewind reclaimed is reported -- until the bytes are re-minted (a
 *        free before S4 was caught through ASan's quarantine; the same
 *        trade velo_arena makes). A mark that is not a LIFO `count` of
 *        this pool (the stale-mark clause of scope_mark.h) may land inside
 *        a body: still never a wrong free, but it truncates a dead body
 *        rather than freeing whole objects.
 *
 * The scoped-pool rewind (velo/lang/scope_mark.h states the
 * mark/rewind contract once for all seven value pools). @p mark is a
 * `count` read earlier from the same pool; everything below it survives
 * byte-identical. The caller proves nothing minted past the mark is still
 * reachable — the rewind itself checks nothing.
 */
void velo_lang_struct_pool_rewind(velo_lang_struct_pool_t *pool, size_t mark);

/**
 * @brief Every struct @p from minted joins @p into at its current position,
 *        as if @p into had minted it last (the VM's per-call long-lived
 *        structs joining the task's pool at a frame's exit, MM v4 slice C):
 *        @p from's chunks up to its bump are relinked after @p into's bump
 *        chunk, with their positions moved past it, so a later rewind of
 *        @p into to a mark taken earlier reclaims them. The kept (empty)
 *        chunks past each pool's bump trade places: @p into keeps @p from's,
 *        @p from takes @p into's, so a pool adopted once per call reuses what
 *        the last rewind emptied rather than growing @p into's chain. The
 *        room left in @p into's old current chunk becomes its chunk behind
 *        when it is the larger. @p from is left empty (`count` 0). Never
 *        allocates; a struct's `owner` still names @p from. NULL-safe; a
 *        no-op when @p from minted nothing.
 */
void velo_lang_struct_pool_adopt(velo_lang_struct_pool_t *into,
                                 velo_lang_struct_pool_t *from);

#endif /* VELO_LANG_STRUCT_H */
