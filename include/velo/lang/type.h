/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file type.h
 * @brief A resolved static type the checker can hand to a backend.
 *
 * The type checker (typecheck.c) computes a rich internal `type_t` for every
 * expression but discards it after the check. The C code generator needs those
 * types to emit native C (an `int64_t` vs a `double` vs a C struct) instead of
 * the boxed `velo_lang_value_t`. So, when asked (velo_lang_typecheck_types),
 * the checker projects each expression's internal type into one of these
 * public, persistent descriptors and records it on the AST node (@ref
 * velo_ast_node::rtype). Originally additive for the C backend alone; the
 * de-boxing work now also has the VM read it (to dispatch on
 * the static type instead of the runtime tag, and to monomorphize generics).
 *
 * The descriptor mirrors the checker's `type_t`: a base kind plus, for the
 * container kinds, the element / key types (recursive), and for a struct the
 * declaration node. For the first (scalar + struct) milestone only @c kind and
 * @c sdecl are populated; @c elem / @c key stay NULL until the collection types
 * are lowered natively.
 */
#ifndef VELO_LANG_TYPE_H
#define VELO_LANG_TYPE_H

#include <stdbool.h>
#include <stdint.h>

struct velo_ast_node;

/** A resolved static-type kind (a public mirror of the checker's ty_kind_t). */
typedef enum {
    VELO_LT_ANY, /**< unknown / unchecked / gradually-typed. */
    VELO_LT_INT,
    VELO_LT_FLOAT,
    VELO_LT_BOOL,
    VELO_LT_NONE,
    VELO_LT_LIST,
    VELO_LT_FUTURE,
    VELO_LT_STRUCT,
    VELO_LT_STRING,
    VELO_LT_PROTOCOL,
    VELO_LT_DICT,
    VELO_LT_SET,
    VELO_LT_ENUM,
    VELO_LT_CHAN,
    VELO_LT_TUPLE,
    VELO_LT_RANGE,
    VELO_LT_FILE,
    VELO_LT_SOCKET,
    VELO_LT_FUNC,
    VELO_LT_VAR,
    VELO_LT_SUM,  /**< a nominal tagged union (`type X = A | B`); sdecl = its
                     SUM_DECL. A sum value is one of its variant structs at
                     runtime, so it is struct-represented (a struct pointer, or
                     None). Appended last so the existing kinds keep their
                     values. */
    VELO_LT_CHAR, /**< a Unicode scalar value (code point); str stays UTF-8
                    bytes. Int-represented at runtime, a distinct static type.
                    Appended last (after SUM) to keep the earlier kinds' values,
                    the same convention as SUM. */
    VELO_LT_ERRUNION, /**< a fallible result `T ! E1 | E2`
                        (docs/lang/error-model.md): elem = the ok type, sdecl =
                        the error decl (one error STRUCT_DECL, or a synthesized
                        anonymous SUM_DECL over several). Appended last, the
                        SUM/CHAR convention. */
    VELO_LT_ARRAY,    /**< THE ARRAY/TENSOR FAMILY: a dense raw storage block of
                         rank >= 1 — `Array[F32]` / `Array[F32, 8]`
                         and `Tensor[F32, [2, 3]]` (T4), which are ONE kind and one
                         runtime object. `Array[F32, 8]` and `Tensor[F32, [8]]` are
                         not merely related: they are the SAME descriptor, so
                         velo_lang_type_eq answers true and no conversion exists to
                         write. Its parameters ride @c dtype, @c ndim and @c dims
                         below — NOT elem/key. Appended last, the SUM/CHAR/ERRUNION
                         convention. */
    VELO_LT_BYTES,    /**< an immutable byte string (`bytes`,
                         docs/bytes-design.md DEC-B-1): at run time the SAME
                         object as a str on both backends (VM
                         `velo_lang_string` under VELO_LANG_STRING, native
                         `velo_cgstr *` under CT_STRING) — a distinct STATIC
                         type only, exactly as `char` is an int at run time.
                         Appended last, the SUM/CHAR/ERRUNION/ARRAY
                         convention. */
    VELO_LT_HANDLE,   /**< an opaque `@extern` HANDLE's SLOT kind:
                         one bare 8-byte slot, the foreign pointer (0 = None),
                         whose bare tag is VELO_LANG_EXTERN. A SLOT kind ONLY:
                         no type descriptor carries it -- a handle's static
                         type is its extern STRUCT (the checker's and the C
                         backend's view, struct_is_extern_handle) -- and
                         velo_lang_slot_kind_of_type (slot.h) is the one place
                         that maps such a type to it, so every VM stamp (a
                         local row, a container column, a struct field, a
                         channel element, a native / extern argument) names
                         it.
                         Appended last, the SUM/CHAR/... convention. */
    VELO_LT_SHARED_DICT, /**< a `shared Dict[K, V]` HANDLE
                            (velo/lang/shared_coll.h): key = K, elem = V.
                            One 8-byte slot, the handle; every holder sees
                            one collection. Appended last. */
    VELO_LT_SHARED_SET,  /**< a `shared Set[T]` HANDLE: elem = T. */
    VELO_LT_SHARED_LIST, /**< a `shared List[T]` HANDLE: elem = T, a dense
                            trie whose keys are the indices. Appended
                            last. */
    VELO_LT_OPTIONAL,    /**< an optional `T | None` over a BY-VALUE payload
                            (docs/optional-design.md DEC-OPT-4; a pointer
                            payload is its own kind, `nullable`): elem = T. A
                            CELL on the VM (tag NONE = absent), the per-payload
                            record velo_cgopt_<token> natively. */
    VELO_LT_SERVED_DICT, /**< a `served Dict[K, V]` HANDLE
                            (velo/lang/served.h): key = K, elem = V. One
                            8-byte slot; every op is a message to its owner
                            task. Appended last. */
    /* APPENDING A KIND? It goes after VELO_LT_SERVED_DICT -- move
       VELO_LT_KIND_COUNT below to name the new last kind. */
} velo_lang_type_kind_t;

/** The number of type kinds (the LAST kind + 1): VELO_DICT_ARG's 6-bit
 *  assert (bytecode.h) and the dict value-cell census test iterate it, so a
 *  kind appended without moving this escapes both. */
#define VELO_LT_KIND_COUNT ((int)VELO_LT_SERVED_DICT + 1)

/** A @c velo_lang_type_t::dims extent that is only known at run time — the
 * `Array[T]` spelling, whose length arrives at the constructor.
 *
 * LEGAL AT RANK 1 ONLY in T4: a `Tensor[…]` spelling folds every extent to a
 * compile-time constant, and a dynamically-SHAPED tensor is T4b's symbolic
 * dimensions (`docs/ai-language-design.md` N1), which is also why the sentinel
 * is a NEGATIVE extent rather than 0 — T4b's dimension VARIABLES take the
 * values <= -2, leaving this one and the ordinary positive extents untouched.
 * A default-initialised descriptor reads as ndim == 0, never as an array.
 *
 * EVERY READER ASKS `dims[i] < 0`, NOT `== VELO_LT_ARRAY_DYNAMIC`, and that is
 * what makes the reservation above real rather than merely written down: on a
 * dimension variable a `== -1` test falls through to the static arm, which
 * would compare a constant index against a NEGATIVE extent and raise a bogus
 * out-of-range compile error, and would emit `-2` as a literal extent. The two
 * spellings are behaviour-identical today, so the forward-safe one is free.
 *
 * EXACTLY ONE READER ASKS THE OTHER QUESTION, and it is the one whose subject
 * is this sentinel itself rather than "is this extent static":
 * `tensor_widens_to` (typecheck_types.c, DEC-49-WIDEN) asks whether the TARGET
 * declined to fix an axis, and a dimension variable has NOT declined — it fixes
 * the axis to whatever the instantiation binds, which `resolve_value_gargs`
 * decides and refuses to take from a run-time length. `< 0` is not wrong there
 * TODAY — assignable's dim-var arm intercepts every symbolic target before that
 * function is reached — but it is the wrong QUESTION, and it would become wrong
 * the day that arm stops intercepting, so it reads
 * `== VELO_LT_ARRAY_DYNAMIC` deliberately and says so at its definition. A new
 * reader belongs on the `< 0` side unless it, too, is asking which negative
 * this is. */
#define VELO_LT_ARRAY_DYNAMIC (-1)

/** A @c velo_lang_type_t::dims extent that is a DIMENSION VARIABLE — the
 * const-generic value parameter at index @p i of the enclosing task's `[…]`
 * list, appearing in a shape position of that task's signature (e.g.
 * `Tensor[F32, [M, K]]`).
 *
 * THE RESERVATION T4 WROTE DOWN, CASHED IN: extents <= -2 were set aside for
 * exactly this, leaving @ref VELO_LT_ARRAY_DYNAMIC (-1) and the ordinary
 * positive extents untouched. The index rides the value rather than a parallel
 * vector because a shape IS an `int64_t[]` on both descriptors — the checker's
 * inline one and this arena-owned one — and a second array would be a second
 * thing to keep in step with `ndim`.
 *
 * A SYMBOLIC EXTENT IS A FRONT-END ARTEFACT AND NOTHING ELSE, and it is worth
 * being exact about WHAT keeps one out of a backend, because that is the
 * invariant a later change could break. Monomorphization substitutes every
 * dimension variable at the CALL and in the CLONE (`subst_tparams` splices each
 * instantiation's folded literal over the name; `subst_dims` resolves the
 * return), so nothing a backend walks carries one. The GENERIC declaration's
 * own signature annotations keep their symbolic recorded types for the whole
 * run — measured — and are out of reach only because both backends skip a
 * generic declaration outright. Both therefore assert
 * @ref velo_lang_type_has_dim_var is false where they first classify an array
 * type, and decline rather than emit if it somehow is: a symbolic extent
 * reaching a backend is a front-end bug, not a program error. */
#define VELO_LT_DIM_VAR_BASE (-2)
/** The extent encoding dimension variable @p i (0-based `[…]` position). */
#define VELO_LT_DIM_VAR(i) ((int64_t)VELO_LT_DIM_VAR_BASE - (int64_t)(i))
/** Is extent @p d a dimension variable (rather than a length or DYNAMIC)? */
#define VELO_LT_DIM_IS_VAR(d) ((d) <= (int64_t)VELO_LT_DIM_VAR_BASE)
/** The `[…]` position dimension-variable extent @p d names. */
#define VELO_LT_DIM_VAR_INDEX(d) ((int)((int64_t)VELO_LT_DIM_VAR_BASE - (d)))

/** A resolved static type. Lives in a velo_lang_typeinfo_t arena for the
 * lifetime of one code-generation pass; do not retain past it. */
typedef struct velo_lang_type {
    velo_lang_type_kind_t kind;
    const struct velo_lang_type *elem; /**< list/set element, dict value; a
                                          TUPLE's UNIFORM element (set only
                                          when every position is the same
                                          type — heterogeneous = NULL); a
                                          FUNC's RETURN type (NULL for an opaque
                                          `Func`); NULL if untyped / n/a. */
    const struct velo_lang_type *key;  /**< dict key; NULL otherwise. */
    const struct velo_ast_node
        *sdecl; /**< STRUCT/PROTOCOL/ENUM decl; else NULL.
                 */
    /** A REFINEMENT's declaration (`type Pos = int where …`), or NULL. The
     * kind and every other field stay the erased base's. CHECKER-ONLY: the
     * struct-clone repoint pass keys a generic struct's clone on it (a
     * `Box[Pos]` and a `Box[int]` are two clones); velo_lang_type_eq ignores
     * it and no backend reads it. */
    const struct velo_ast_node *refine;
    /** TUPLE: the per-position element types (arena-owned array); FUNC: the
     * PARAMETER types in order (the signature persists so
     * the native backend can spell a typed per-signature ABI; an opaque
     * `Func` has none). NULL/0 for every other kind. A tuple's arity is part
     * of its type: `Tuple[int]` and `Tuple[int, int]` are distinct.
     *
     * `nelems >= 1` for any tuple a PROGRAM can write, but not universally:
     * project_type's error-recovery paths can hand back a TUPLE with no
     * positions, which is why velo_lang_type_value_count has an arm for it. */
    const struct velo_lang_type *const *elems;
    uint32_t nelems;
    /** VELO_LT_ARRAY only: the SHAPE — one extent per axis, in axis order, or
     * @ref VELO_LT_ARRAY_DYNAMIC at a rank-1 array's single axis. Arena-owned
     * and `ndim` long; NULL with `ndim == 0` for every other kind.
     *
     * A SLOT OF ITS OWN, not `nelems` and not `elem`/`key`, and that is the
     * whole point of the separate slot. A generic STRUCT's
     * type arguments ride `elem`/`key` — literally the list-element and
     * dict-key slots, reused — and `repoint_rtype` reconstructs a struct
     * instantiation's argument tuple FROM those two slots, requiring a unique
     * clone match. Putting a value argument there is what made user-struct
     * value generics a descriptor rewrite rather than a checker change.
     * `Array`/`Tensor` are BUILTINS, so they take their own
     * arm: no struct-specialization site reads these fields, no reader of
     * `elem`/`key` changes meaning, and `Array[F32, 8]` / `Array[F32, 9]` /
     * `Array[F32]` / `Tensor[F32, [2, 3]]` are four distinct descriptors
     * without any of that.
     *
     * A POINTER RATHER THAN AN INLINE VECTOR, and the reason is header weight
     * rather than size: an inline `dims[VELO_TENSOR_MAX_RANK]` needs the rank
     * constant, which lives in the `velo/lang/dtype.h` leaf, and T2 MEASURED
     * that pulling that leaf into this header takes it from 307 to 1168
     * preprocessed lines across the fifteen files that include it. `elems` /
     * `nelems` (a tuple's per-position vector) is the same shape, owned by the
     * same typeinfo arena and freed with it, so this adds no new lifetime
     * rule. The CHECKER's own descriptor is inline instead — it is a by-value
     * struct in one TU that already includes the leaf. */
    const int64_t *dims;
    /** VELO_LT_ARRAY only: the rank (axes), 1..VELO_TENSOR_MAX_RANK. Zero for
     * every other kind, which is what makes "is this an array descriptor"
     * answerable without reading `dims`. */
    uint8_t ndim;
    /** VELO_LT_ARRAY only: the storage format, a @c velo_dtype_t id.
     *
     * A plain integer rather than the enum, deliberately: `velo/lang/dtype.h`
     * is a 600-line `static inline` leaf, and this header is included by
     * fifteen files that have no business paying for it — the same measured
     * call that kept `velo_lang_dtype_from_name` out of here in T2. Convert at
     * the (few) use sites that actually decode a dtype. */
    uint8_t dtype;
    /** VELO_LT_ARRAY only: WHERE THE BLOCK'S BYTES LIVE — a
     * @ref velo_lang_device_t id (naming.md R14).
     *
     * @c VELO_LANG_DEVICE_HOST is 0 on purpose, and that is what keeps this
     * field free rather than a sweep: every descriptor the tree mints is
     * zero-initialised (the checker's `type_t` literals, `ti_new`'s calloc),
     * so an untagged `Tensor[F32, [2, 3]]` and an explicit
     * `Tensor[F32, [2, 3], device=host]` produce the SAME descriptor without
     * a single existing constructor learning the field. Only the two bracket
     * resolvers in typecheck_annot.c ever write it.
     *
     * Read by exactly one consumer today, @ref velo_lang_type_eq — neither
     * backend learns the field, because neither can be handed a non-host
     * tensor: `host` is the only value the bracket accepts and every other
     * device is a compile error naming the gap (T6-1). It sits beside `dtype`
     * for the same reason `dtype` is a plain integer rather than its enum:
     * this header is included by fifteen files, and the byte lands in
     * existing padding. */
    uint8_t device;
    /** VELO_LT_FUNC only: the function type's EFFECT SET, a mask of
     * @ref VELO_LANG_FX_PARKS / @ref VELO_LANG_FX_MUTATES
     * (docs/function-effects-design.md). Zero (pure) for every other kind.
     * Read by the checker's own back passes; neither backend nor
     * @ref velo_lang_type_eq reads it (no ABI, no closure name). */
    uint8_t effects;
    /** A `T | None` over a POINTER payload (str, bytes, List / Dict / Set, a
     * uniform tuple; docs/optional-design.md DEC-OPT-4 (a)): the kind and
     * every other field are the payload's, and the NULL pointer (the VM's
     * slot 0) is None, so every reader that does not ask about None sees the
     * payload. A by-value payload is VELO_LT_OPTIONAL instead. Readers that
     * DO ask: the equality and str() / print lowerings of both backends and
     * @ref velo_lang_type_eq (a `str` is not a `str | None`). */
    bool nullable;
    /** VELO_LT_FUNC only: the `mut` parameter positions (bit i =
     * parameter i is `mut`), for the same back passes; zero otherwise.
     * Lands in existing padding. */
    uint32_t mut_params;
} velo_lang_type_t;

/** A function type's effect: a call may suspend the calling task. */
#define VELO_LANG_FX_PARKS 1u
/** A function type's effect: a call may write state the callee captured,
 * which its call site cannot see (a `mut` parameter is not one). */
#define VELO_LANG_FX_MUTATES 2u

/** Where an array/tensor's storage block lives (naming.md R14).
 *
 * `host` is the only value v1 admits; `cuda` / `metal` / `rocm` are the
 * vocabulary R14 reserves for the phase that brings a device backend, and a
 * program naming one today gets a compile error saying so rather than a stub
 * that silently runs on the CPU. HOST is 0 so that "untagged" and "host" are
 * the same descriptor — see @ref velo_lang_type_t's `device`. */
typedef enum {
    VELO_LANG_DEVICE_HOST = 0 /**< host memory: the default and, in v1, the
                                 only legal device. */
} velo_lang_device_t;

/** Does @p t carry a SYMBOLIC extent — a @ref VELO_LT_DIM_VAR dimension
 * variable — in its shape?
 *
 * THE BACKENDS' ONE QUESTION, and it is one function so the two cannot answer
 * it differently. A `true` here means the front end handed a backend a generic
 * signature it should have cloned away; each backend asserts on it and declines
 * rather than reading a negative number as a length. NOT recursive: a shape
 * belongs to the array descriptor itself, and `array_fence` refuses an array
 * inside any container, so there is no nested one to find.
 *
 * Out of line, beside velo_lang_type_eq, for the reason that keeps this header
 * light: it is a compile-time belt asked where a backend classifies a type, not
 * an inner-loop primitive — nothing here would repay a definition in a header
 * fifteen files include. */
bool velo_lang_type_has_dim_var(const velo_lang_type_t *t);

/** Structural equality of two resolved types: same kind, same nominal
 * declaration, recursively equal element/key types. NULL (untyped / n/a)
 * equals only NULL. This is the ONE definition of "are these the same type"
 * for every consumer of the descriptor: the same type reaches a consumer as
 * different descriptor NODES depending on provenance (an annotation's vs a
 * call return's), so pointer comparison is not usable — it over-declined real
 * programs when the C backend's rebinding gate tried it, while the VM
 * compiler's monomorphization had this equality as a private static the C
 * backend could not reach. Compile-time machinery, not a runtime hot path.
 * Ignores `refine` (refinements are erased for the backends; the checker's
 * `desc_type_same` alone compares it), but not `nullable`. */
bool velo_lang_type_eq(const velo_lang_type_t *a, const velo_lang_type_t *b);

/** Does a `T | None` over payload @p t ride the payload's NULL pointer
 * (docs/optional-design.md DEC-OPT-4 (a): str, bytes, List / Dict / Set, a
 * uniform tuple), its descriptor being @p t marked `nullable`? The ONE
 * copy of the rule: the checker's tc_opt_rides_null_niche asks it of a
 * payload's projected kind, and a backend that rebuilds an optional from
 * its payload asks it too (the C backend's narrowed-read identity,
 * codegen_types_frame.c cg_ident_identity). It reads only @p t's kind and
 * whether its `elem` is set (the checker's question passes a stand-in
 * elem); a rule that reads more must change tc_opt_rides_null_niche too. */
bool velo_lang_type_rides_null_niche(const velo_lang_type_t *t);

/** Is `T | None` over the descriptor @p t represented by @p t itself? True
 * for an optional (`T | None | None` flattens), a struct / sum / protocol
 * reference (already nullable), a payload already marked `nullable`, or one
 * that rides the null niche: the backends' representation of what the
 * checker's subst and project_type make of a generic `T | None` at such a
 * T, asked of a resolved type argument: the C backend's ctype_of_type and the
 * VM's struct layout (struct.c field_kind / field_rtype). */
bool velo_lang_type_absorbs_none(const velo_lang_type_t *t);

/** How many VALUES destructuring @p t yields: a tuple's arity, otherwise 1.
 *
 * `None` counts ONE. It is a value that binds a name — `x = f()` on a
 * `-> None` task compiles, runs, and `x == None` is true. An earlier version
 * answered 0 here, which was one CALLER's rule wearing a general name: the
 * checker drops a None C-return from an `@extern`'s result tuple, but that is
 * a fact about composing that tuple, not about how many values None is. That
 * substitution is precisely what this accessor exists to stop, so it must not
 * commit it.
 *
 * NULL returns 0, and 0 is the UNKNOWN sentinel — "the checker recorded no
 * type here" — never an arity. A caller must handle it as unknown rather than
 * let it fall through as "not more than one": doing exactly that turned a
 * decline into uncompilable C once already.
 *
 * ARITY IS A SEMANTIC QUESTION AND HAS ITS OWN ACCESSOR ON PURPOSE. The C
 * backend must not answer it by asking a REPRESENTATION question — whether the
 * type lowers as the per-shape by-value `CT_TUPLE` — and the two agree for
 * most types but not all: a UNIFORM tuple (`Tuple[int, int]`) is
 * runtime-identical to a list and does NOT lower as CT_TUPLE. So "is it more
 * than one value" read ONE for two values, and an `@extern` returning an i32
 * alongside an `Out[i32]` — an extremely common C signature — silently DROPPED
 * the C result. Representation and arity are independent; this reads only the
 * arity, from `nelems`, which is part of the type either way.
 *
 * Ask this wherever the question is "how many values". Never a ctype.
 *
 * Lang-level rather than codegen-local so both backends can share one answer.
 * Today only the C backend calls it — the VM's out-param assembly counts as it
 * fills, from a runtime descriptor with no velo_lang_type_t in hand — so this
 * placement is forward-looking, not yet a realized sharing. */
uint32_t velo_lang_type_value_count(const velo_lang_type_t *t);

#endif /* VELO_LANG_TYPE_H */
