/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* Boundary-copy admissibility: which
 * containers, structs, sums and protocols may cross a task boundary by deep
 * copy, the held-handle classification the copy emitters read, and protocol
 * dispatch. The struct-graph classification (graph node, ref target, the
 * per-instantiation copy sets) is codegen_native_graph.c. */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h> /* realloc, free: the copy-walk memo */

#include "velo/lang/ast.h"
#include "velo/lang/capture_plan.h" /* velo_lang_capture_set_t */
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_refusal_walk_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/crossing.h"
#include "velo/lang/dtype.h" /* velo_dtype_name (array helpers) */
#include "velo/lang/type.h"

#include "typecheck_internal.h" /* struct_satisfies_protocol: the checker's rule */

static bool type_is_extern_handle(const struct velo_lang_type *t);

/* Whether a `Chan` FIELD counts as boundary-copyable (shared by pointer) —
 * true everywhere except inside cg_crossing's RESULT / channel-ELEMENT / pfor
 * cells, which clear it for their one query (cg_chan_field_share_set).
 * File-static, single-threaded like the rest of the emitter. */
static bool g_chan_field_share = true;

/* @ref cg_chan_field_counted_set: set only inside cg_crossing's E7 query,
 * with g_chan_field_share; single-threaded like it. */
static bool g_chan_field_counted = false;

/* @ref cg_refuse_edge_set: set only inside cg_crossing for an edge whose
 * emitter delivers a run-time refusal (DEC-ND-6); single-threaded like the
 * flags above. */
static bool g_refuse_edge_ok = false;

/* True with g_refuse_edge_ok when the edge also rejects the conduits (a Chan,
 * a shared collection, a future): behind a protocol the VM refuses those
 * there, per value, where it shares them across a spawn argument. */
static bool g_refuse_edge_conduits = false;

/* True while a protocol's satisfiers are walked for the run-time refusal: a
 * File / Socket field is then boundary-copyable, because the copy's refusal
 * check (velo_cgrefuse_<S>) runs first and stops a value that holds one. */
static bool g_refuse_handles = false;

/* With g_refuse_handles, the walk also carries a Chan / shared / served
 * field bitwise (the conduit leaves of g_refuse_edge_conduits' edges). */
static bool g_refuse_conduits = false;

/* @ref cg_refuse_edge_set (codegen_copy_internal.h). */
bool
cg_refuse_edge_set(bool ok)
{
    bool prev = g_refuse_edge_ok;
    g_refuse_edge_ok = ok;
    return prev;
}

/* @ref cg_refuse_conduits_set (codegen_copy_internal.h). */
bool
cg_refuse_conduits_set(bool conduits)
{
    bool prev = g_refuse_edge_conduits;
    g_refuse_edge_conduits = conduits;
    return prev;
}

/* @ref cg_refuse_walk_get (codegen_refusal_walk_internal.h). */
cg_refuse_walk_t
cg_refuse_walk_get(void)
{
    return (cg_refuse_walk_t){.handles = g_refuse_handles,
                              .edge = g_refuse_edge_ok,
                              .conduits = g_refuse_conduits};
}

/* @ref cg_refuse_walk_set (codegen_refusal_walk_internal.h). */
cg_refuse_walk_t
cg_refuse_walk_set(cg_refuse_walk_t mode)
{
    cg_refuse_walk_t prev = cg_refuse_walk_get();
    g_refuse_handles = mode.handles;
    g_refuse_edge_ok = mode.edge;
    g_refuse_conduits = mode.conduits;
    return prev;
}

/* @ref cg_refuse_edge_conduits (codegen_refusal_walk_internal.h). */
bool
cg_refuse_edge_conduits(void)
{
    return g_refuse_edge_conduits;
}

bool
cg_chan_field_share_set(bool share)
{
    bool prev = g_chan_field_share;
    g_chan_field_share = share;
    return prev;
}

/* @ref cg_chan_field_shared (codegen_copy_internal.h). */
bool
cg_chan_field_shared(void)
{
    return g_chan_field_share;
}

/* @ref cg_chan_field_counted (codegen_copy_internal.h). */
bool
cg_chan_field_counted(void)
{
    return g_chan_field_counted;
}

/* @ref cg_chan_field_counted_set (codegen_copy_internal.h). */
bool
cg_chan_field_counted_set(bool counted)
{
    bool prev = g_chan_field_counted;
    g_chan_field_counted = counted;
    return prev;
}

/* Forward-declared: defined below, needed by container_crosses_boundary_ok_
 * rec's LIST arm (LG-S6/JL-S1) to admit a List whose element is a
 * boundary-copyable sum/protocol, threading the SAME cycle-guard stack — this
 * is what catches the sum -> variant -> List[sum] -> sum re-entry
 * instead of resetting to a fresh path at depth 0. */
static bool cgproto_type_boundary_copyable_rec(const cg_t *cg,
                                               const struct velo_lang_type *t,
                                               const velo_ast_node_t **path,
                                               int depth);

/* @ref container_crosses_boundary_ok, recursive: @p path threads the same
 * struct-decl cycle guard as the gate. @p allow_struct_elem admits a
 * List[struct] / Dict[*,struct] (recursing into the element struct's
 * copyability) — both a container that is a struct FIELD (whose copy inlines
 * the per-element struct __rec loop) AND a BARE container arg / result now pass
 * true: the async privatise/fulfill routes a bare container of structs through
 * the generated <pfx><S>__rec helper, seeding a fresh src->copy map at the
 * boundary.
 */
static bool
container_crosses_boundary_ok_rec(const cg_t *cg,
                                  const struct velo_lang_type *t,
                                  const velo_ast_node_t **path, int depth,
                                  bool allow_struct_elem)
{
    if (t == NULL) {
        return false;
    }
    cg_ctype_t ct = ctype_of_type(t);
    if (ct == CT_SET_I64 || ct == CT_SET_STR) {
        return true;
    }
    if (ct == CT_SET_STRUCT) {
        /* A set of structs is a velo_list_i64 of struct ptrs, like a list of
         * structs — each element deep-copied via its struct's __rec worker. */
        if (allow_struct_elem) {
            return struct_decl_boundary_copyable_rec(cg, nominal_decl(t->elem),
                                                     NULL, path, depth);
        }
        return false;
    }
    if (ct == CT_LIST_I64) {
        cg_ctype_t et = ctype_of_type(t->elem); /* the List ELEMENT type */
        if (ct_is_scalar(et) || et == CT_ENUM || et == CT_STRING) {
            return true;
        }
        if (type_crosses_by_aligned_copy(t->elem)) {
            /* An `Array`/`Tensor` ELEMENT — READER EIGHT of
             * the predicate, not an inline `== CT_ARRAY`. Each element is
             * deep-copied by velo_cglist_array_dup (container_dup_fn names it,
             * cgarray.h defines it), which calls velo_cgarray_copy per slot —
             * never the raw slot dup velo_cglist_i64_dup does for a scalar
             * list, which would leave N descriptors pointing into the source
             * arena. The LG-S6 cgproto-element shape exactly, one element kind
             * over. NOT gated on allow_struct_elem: an array carries no struct
             * graph, so there is no per-element __rec worker and no map to
             * seed — the dup is total over any array, which is also why it
             * needs no cycle guard. */
            return true;
        }
        if (type_is_extern_handle(t->elem)) {
            /* A List of @extern handles: the slots are bare C pointers,
             * SHARED by value (the raw slot dup). */
            return true;
        }
        if (et == CT_STRUCT && allow_struct_elem) {
            /* inst == NULL: a GENERIC element struct declines here; the copy
             * generator mints its container per instantiation
             * (cg_container_copy_kind reads it next). */
            return struct_decl_boundary_copyable_rec(cg, nominal_decl(t->elem),
                                                     NULL, path, depth);
        }
        if (et == CT_FUNC) {
            /* A FUNCTION-VALUE element: each slot is a record
             * pointer re-minted in the destination arena by the element
             * signature's per-element dup (velo_cglist_fn_dup_<m>, emitted
             * for every registered signature beside its dispatcher), never
             * the raw slot dup -- a shared record pointer would dangle once
             * the source arena dies. Crosses iff every lambda of the
             * signature copies (fn_sig_crosses_boundary_ok). Not gated on
             * allow_struct_elem for the reason the Array arm is not: the dup
             * threads the enclosing walk's seen-map itself. */
            return fn_sig_crosses_boundary_ok(cg, t->elem);
        }
        if ((et == CT_SUM || et == CT_PROTOCOL) && allow_struct_elem) {
            /* LG-S6/DEC-LG-8: a sum/protocol ELEMENT crosses iff every struct
             * that could sit behind it is boundary-copyable — the same
             * "every variant/satisfier copyable" rule a BARE sum/protocol
             * value already uses (cgproto_type_boundary_copyable). At the
             * boundary each cell is re-minted in the destination arena by
             * container_dup_fn's cgproto arm (velo_cglist_proto_dup), which
             * calls velo_cgproto_copy per element — never the raw slot dup
             * velo_cglist_i64_dup uses for a scalar list, which would leave a
             * cell POINTER dangling once the source arena dies. Gated on
             * allow_struct_elem for the same reason the struct-element arm
             * above is: both are by-reference element kinds needing their own
             * deep copy, not a flat slot copy. Threads `path`/`depth` (JL-S1)
             * so a sum/protocol re-entered through THIS edge (sum -> variant
             * -> List[sum] -> same sum) is caught by the cycle guard instead
             * of re-walking forever (the guardless public entry would recurse
             * unboundedly). */
            return cgproto_type_boundary_copyable_rec(cg, t->elem, path, depth);
        }
        return false;
    }
    if (ct == CT_DICT_SI || ct == CT_DICT_II) {
        cg_ctype_t vt = ctype_of_type(t->elem); /* the dict VALUE type */
        if (ct_is_scalar(vt) || vt == CT_ENUM) {
            return true;
        }
        if (type_crosses_by_aligned_copy(t->elem)) {
            /* An `Array`/`Tensor` VALUE: the same reader as
             * the List arm above, through velo_cgdict_si_array_dup /
             * velo_cgdict_ii_array_dup. A sum/protocol VALUE
             * has its own (velo_cgdict_{si,ii}_proto_dup, below):
             * the plain velo_cgdict_*_dup copy the VALUE SLOTS RAW, so every
             * by-reference value needs a per-value dup. */
            return true;
        }
        if (type_is_extern_handle(t->elem)) {
            return true; /* a Dict of @extern handles: raw slots */
        }
        if (vt == CT_STRUCT && allow_struct_elem) {
            /* A dict of a boundary-copyable struct VALUE: each value is deep-
             * copied through the value struct's __rec worker, threading the
             * shared map; keys are duped (str) / copied (int). inst == NULL: a
             * generic value struct declines (see the List case above). */
            return struct_decl_boundary_copyable_rec(cg, nominal_decl(t->elem),
                                                     NULL, path, depth);
        }
        if ((vt == CT_SUM || vt == CT_PROTOCOL) && allow_struct_elem) {
            /* A sum/protocol VALUE: the List arm's rule, through
             * velo_cgdict_{si,ii}_proto_dup -- each cell re-minted in the
             * destination arena, threading the SAME cycle guard so a sum
             * reaching back through its own dict (Env.vars -> Closure -> Env)
             * is caught instead of re-walked. */
            return cgproto_type_boundary_copyable_rec(cg, t->elem, path, depth);
        }
        if (vt == CT_FUNC) {
            /* A FUNCTION-VALUE value: the List arm's rule,
             * through velo_cgdict_si_fn_dup_<m> / velo_cgdict_ii_fn_dup_<m>. */
            return fn_sig_crosses_boundary_ok(cg, t->elem);
        }
        return false;
    }
    return false;
}

/* True if a List/Set/Dict of type @p t is boundary-copyable: a Set[int]/[str],
 * a List of scalar / string / boundary-copyable-struct / boundary-copyable-
 * sum-or-protocol elements, or a Dict of scalar or boundary-copyable-struct
 * values (int/str keys). Keys / str elements are deep-copied (duped); a
 * struct element/value is copied via the cycle/sharing-safe struct copy —
 * both as a struct FIELD (the copy inlines the per-element __rec loop) AND at
 * a BARE boundary (the async privatise/fulfill routes it through the
 * generated <pfx><S>__rec helper, seeding a fresh map); a sum/protocol LIST
 * element is copied per-element by velo_cglist_proto_dup (LG-S6/DEC-LG-8),
 * which re-mints a fresh arena cell for each copied {tag, obj} pair — so is a
 * str- / int-keyed Dict's sum/protocol VALUE (velo_cgdict_{si,ii}_proto_dup;
 * a struct-keyed one stays declined, named at the boundary gate). A
 * List/set/dict of a by-reference NON-struct/cgproto element (List of List,
 * dict of List) are EXCLUDED — a flat copy would alias the source arena. A List
 * / Dict of `@extern` HANDLES is admitted: each slot is a bare C pointer,
 * SHARED by value through the raw slot dup, and container_elem_struct_of
 * answers NULL for it so no per-element __rec helper is asked for. Used by the
 * struct-field copy and the async boundary. */
bool
container_crosses_boundary_ok(const cg_t *cg, const struct velo_lang_type *t)
{
    const velo_ast_node_t *path[VELO_CG_MAX_STRUCT_COPY_DEPTH];
    /* The bare boundary (spawn arg / await result) admits a container of
     * structs too: the async privatise/fulfill route it through the generated
     * container-of-struct copy helper (seeding a fresh src->copy map). */
    return container_crosses_boundary_ok_rec(cg, t, path, 0, true);
}

/* @ref container_crosses_boundary_path_ok (codegen_copy_internal.h). */
bool
container_crosses_boundary_path_ok(const cg_t *cg,
                                   const struct velo_lang_type *t,
                                   const velo_ast_node_t **path, int depth)
{
    return container_crosses_boundary_ok_rec(cg, t, path, depth, true);
}

/* @ref container_elem_is_fn (codegen_copy_internal.h). */
bool
container_elem_is_fn(const struct velo_lang_type *t)
{
    const struct velo_lang_type *rt = tsubst_resolve(t);
    if (rt == NULL) {
        return false;
    }
    cg_ctype_t ct = ctype_of_type(rt);
    if (ct != CT_LIST_I64 && ct != CT_DICT_SI && ct != CT_DICT_II) {
        return false;
    }
    return ctype_of_type(tsubst_resolve(rt->elem)) == CT_FUNC;
}

/* @ref container_elem_is_cgproto (codegen_copy_internal.h). */
bool
container_elem_is_cgproto(const struct velo_lang_type *t)
{
    const struct velo_lang_type *rt = tsubst_resolve(t);
    if (rt == NULL) {
        return false;
    }
    cg_ctype_t ct = ctype_of_type(rt);
    if (ct != CT_LIST_I64 && ct != CT_DICT_SI && ct != CT_DICT_II &&
        ct != CT_DICT_STRUCT) {
        return false;
    }
    return ct_is_cgproto(ctype_of_type(tsubst_resolve(rt->elem)));
}

/* The velo_cg*_dup helper that deep-copies a boundary-copyable CONTAINER ctype
 * (List / Set / Dict) into a destination arena. @p elem_ct is the List ELEMENT
 * (or Dict VALUE) ctype: a str-element list dups each string, a
 * sum/protocol-element list re-mints each element's cell via velo_cgproto_copy
 * (LG-S6/DEC-LG-8, velo_cglist_proto_dup), an ARRAY element/value deep-copies
 * each block with velo_cgarray_copy (velo_cglist_array_dup /
 * velo_cgdict_*_array_dup), and a scalar element copies the slots raw. A SET
 * still fixes its element handling by the ctype alone, so CT_OTHER is the
 * honest @p elem_ct there. NULL for a non-container ctype.
 *
 * AN ARRAY ELEMENT'S DUP TAKES A SECOND ARGUMENT — the element format, which
 * neither the descriptor nor the list carries — and that argument has its own
 * single owner, container_dup_dtype_name below. The two are read TOGETHER at
 * every site; a site that writes the name without the argument does not
 * compile, which is the property that keeps them paired.
 *
 * The one owner of the container→dup mapping — the struct-field copy, the
 * spawn-argument snapshot, the child fulfill and the channel send all route
 * through it, so they cannot drift. */
const char *
container_dup_fn(cg_ctype_t ct, cg_ctype_t elem_ct)
{
    switch (ct) {
    case CT_LIST_I64:
        if (elem_ct == CT_STRING) {
            return "velo_cglist_str_dup";
        }
        if (elem_ct == CT_SUM || elem_ct == CT_PROTOCOL) {
            return "velo_cglist_proto_dup";
        }
        if (elem_ct == CT_ARRAY) {
            return "velo_cglist_array_dup";
        }
        return "velo_cglist_i64_dup";
    case CT_SET_I64:
        /* carries the keyed columns */
        return "velo_cgset_i64_dup";
    case CT_SET_STR:
        /* carries the keyed columns */
        return "velo_cgset_str_dup";
    case CT_DICT_SI:
        if (elem_ct == CT_SUM || elem_ct == CT_PROTOCOL) {
            return "velo_cgdict_si_proto_dup";
        }
        return elem_ct == CT_ARRAY ? "velo_cgdict_si_array_dup"
                                   : "velo_cgdict_si_dup";
    case CT_DICT_II:
        if (elem_ct == CT_SUM || elem_ct == CT_PROTOCOL) {
            return "velo_cgdict_ii_proto_dup";
        }
        return elem_ct == CT_ARRAY ? "velo_cgdict_ii_array_dup"
                                   : "velo_cgdict_ii_dup";
    default:
        return NULL;
    }
}

/* @ref native_copy_shape_ok (codegen_copy_internal.h). */
bool
native_copy_shape_ok(const velo_ast_node_t *recv)
{
    switch (ctype_of(recv)) {
    case CT_LIST_I64:
    case CT_SET_I64:
    case CT_SET_STR:
    case CT_SET_STRUCT:
    case CT_DICT_SI:
    case CT_DICT_II:
    case CT_DICT_STRUCT:
    case CT_STRUCT:
    case CT_SUM:
    case CT_PROTOCOL:
    case CT_ARRAY: /* the same Array shape velo_cgarray_copy crosses with */
        return true;
    default:
        return false;
    }
}

/* @ref native_deepcopy_shape_ok (codegen_copy_internal.h). */
bool
native_deepcopy_shape_ok(const cg_t *cg, const velo_ast_node_t *recv,
                         arg_copy_kind_t *kind, const char **why)
{
    cg_ctype_t ct = ctype_of(recv);
    const struct velo_lang_type *t = tsubst_resolve(recv->rtype);
    cg_cross_ctx_t ctx = {.ct = ct, .t = t};
    cg_crossing_t cr = cg_crossing(cg, VELO_LANG_CROSS_DEEPCOPY,
                                   cg_cross_classify(ct, t), &ctx);
    if (cr.mode != CG_CROSS_MODE_COPY) {
        if (why != NULL) {
            *why = cr.reason != NULL ? cr.reason
                                     : "x.deepcopy() of a value with no "
                                       "native deep copy";
        }
        return false;
    }
    if (kind != NULL) {
        *kind = cr.copy;
    }
    return true;
}

/* @ref container_dup_dtype_name (codegen_copy_internal.h). */
const char *
container_dup_dtype_name(const struct velo_lang_type *t)
{
    return cg_array_dtype_name(container_elem_type_of(tsubst_resolve(t)));
}

/* The ctype of a container TYPE's element (a List/Set element, or a Dict
 * VALUE) — t->elem, or CT_OTHER if @p t is NULL. Lets a TU that only
 * forward-declares velo_lang_type (codegen_async.c) route a List dup by its
 * element (str vs slot) without reaching into the type. */
cg_ctype_t
container_elem_ctype_of(const struct velo_lang_type *t)
{
    return t != NULL ? ctype_of_type(t->elem) : CT_OTHER;
}

/* The element TYPE of an elem-bearing type (List[T]/Set[T]/Chan[T] -> T, a
 * Dict's VALUE), NULL if absent. The pointer form of container_elem_ctype_of,
 * for a TU that only forward-declares velo_lang_type and has to pass the
 * element type on to a type-keyed predicate. */
const struct velo_lang_type *
container_elem_type_of(const struct velo_lang_type *t)
{
    return t != NULL ? t->elem : NULL;
}

/* The struct decl of a container TYPE's element/value (t->elem), or NULL if the
 * element is not a struct. Lets codegen_async.c (which only forward-declares
 * velo_lang_type) route a bare List/Dict of structs to its copy helper. The
 * CT_STRUCT guard is load-bearing: nominal_decl also resolves an ENUM element
 * to its decl, but an enum-element container has NO __rec helper (only structs
 * get one) and copies by value through container_dup_fn — so returning the enum
 * decl here would emit a call to a never-defined <pfx><Enum>__rec (mirrors the
 * same guard in field_ref_struct). */
const velo_ast_node_t *
container_elem_struct_of(const struct velo_lang_type *t)
{
    const velo_ast_node_t *sd = container_elem_decl_of(t);
    return sd != NULL && struct_is_extern_handle(sd) ? NULL : sd;
}

/* @ref container_elem_decl_of (codegen_copy_internal.h). */
const velo_ast_node_t *
container_elem_decl_of(const struct velo_lang_type *t)
{
    if (t == NULL || ctype_of_type(t->elem) != CT_STRUCT) {
        return NULL;
    }
    return nominal_decl(t->elem);
}

/** Whether recorded type @p t is an @extern handle: struct-ctyped, a bare C
 * pointer shared by value. Resolves a bound type parameter (ctype_of_type,
 * nominal_decl); velo_lang_type_is_extern_handle (slot.h) reads the recorded
 * kind alone. Readers: container_crosses_boundary_ok_rec's List and Dict
 * element arms (codegen_native.c). */
static bool
type_is_extern_handle(const struct velo_lang_type *t)
{
    return ctype_of_type(t) == CT_STRUCT &&
           struct_is_extern_handle(nominal_decl(t));
}

/* The C runtime type name for a container ctype (the pointee of a
 * `<type> *velo__copy`). Set[int]/Set[str] reuse the List storage. NULL for a
 * non-container ctype. */
const char *
container_c_type(cg_ctype_t ct)
{
    switch (ct) {
    case CT_LIST_I64:
    case CT_SET_I64:
    case CT_SET_STR:
    case CT_SET_STRUCT:
        return "velo_list_i64";
    case CT_DICT_SI:
        return "velo_cgdict";
    case CT_DICT_II:
    case CT_DICT_STRUCT: /* same storage; the helpers differ, not the type */
        return "velo_cgdict_ii";
    default:
        return NULL;
    }
}

/* True if struct @p sdecl can be DEEP-COPIED across a task boundary by the
 * generated velo_cguser_<T>___I___copy (see emit_native_struct_copy_one). Each
 * field must be one the copy can faithfully clone into the destination arena:
 *   - a SCALAR (int/float/bool/enum): copied by a flat field assignment.
 *   - a STRING: deep-copied with velo_cgstr_dup (fresh header AND byte buffer).
 *   - a STRUCT field, or a List/Set/Dict of a struct element/value
 *     (container_crosses_boundary_ok): deep-copied through the (element)
 *     struct's own copy — map-threaded (velo__seen) whenever either side is a
 *     GRAPH node (struct_is_graph_node), so a cycle (a linked list / tree /
 *     graph) terminates and a node reached by two paths copies once.
 *   - a bare sum/protocol field, or a List[<sum/protocol>] (JL-S3):
 *     deep-copied through velo_cgproto_copy__rec / velo_cglist_proto_
 *     dup__rec, threading the SAME src->copy map across the cgproto edge — a
 *     struct reached through an ordinary struct edge AND a cgproto edge
 *     copies once, and a self-recursive sum (a List[<sum>] field reaching
 *     back into the same sum) terminates exactly as a struct cycle does.
 *   - any other boundary-copyable LIST / SET / DICT (of int/str, or a
 *     scalar-value Dict): deep-copied element-wise with a velo_cg*_dup
 *     helper (str keys/elements duped).
 * Every other field kind is excluded, and the exclusion is load-bearing for
 * memory safety, not merely conservative:
 *   - a HANDLE field (File / Socket): a flat copy aliases the fd, so freeing
 *     both the child's and the owner's copy would DOUBLE-CLOSE it (exactly what
 *     native_spawn_ok excludes for a bare handle arg).
 *   - a Chan / Func / range field, or a Dict[K, <sum/protocol>] value (no dup
 *     helper exists yet): a fat pointer whose env/obj can point
 *     into the source arena and dangle (range is safe by value but out of the
 *     documented scope).
 * A GENERIC struct is excluded (its copy name would need the per-instantiation
 * suffix), and an OPAQUE @extern struct (decl_is_extern: field-less, and the
 * emit driver skips it, so no copy fn exists) — the gate and the emitter stay
 * in lockstep. A plain field-less struct is vacuously copyable: a fresh arena
 * alloc gives it the distinct identity a value copy wants. */
/* Field @p f's type under struct @p sdecl's instantiation @p inst, with the
 * type's OWN args (elem/key) resolved through the enclosing substitution. A
 * COMPOUND field type — a generic field struct (`left: Leaf[T]`) or a container
 * (`xs: List[T]`) — carries the enclosing struct's parameter in its args, which
 * field_type / tsubst_resolve leave open (they resolve only a TOP-LEVEL var);
 * so bind {sdecl's params -> inst's args} and resolve each arg, producing the
 * concrete `Leaf[int]` / `List[int]`. Returns that copy for such a
 * compound type, else the raw field type (a scalar / bare-parameter field that
 * field_ctype already resolved, or a non-generic enclosing struct). */
static const struct velo_lang_type *
field_type_resolved(const velo_ast_node_t *sdecl,
                    const struct velo_lang_type *inst, const velo_ast_node_t *f)
{
    const struct velo_lang_type *raw = field_type(sdecl, inst, f);
    if (raw == NULL ||
        (raw->kind != VELO_LT_STRUCT && raw->kind != VELO_LT_LIST &&
         raw->kind != VELO_LT_DICT && raw->kind != VELO_LT_SET)) {
        return raw;
    }
    struct tsubst_entry sub[2];
    int nsub = struct_inst_subst(sdecl, inst, sub);
    if (nsub == 0) {
        return raw; /* non-generic enclosing struct: no args to substitute */
    }
    tsubst_saved_t save = tsubst_bind(sub, nsub);
    const struct velo_lang_type *deep = tsubst_deep(raw);
    tsubst_restore(save);
    return deep;
}

/* True if @p node already appears in the cycle-guard stack @p path[0..depth).
 * The one copy of the linear scan struct_decl_boundary_copyable_rec /
 * sum_decl_boundary_copyable_rec / protocol_decl_boundary_copyable_rec use to
 * detect "already being checked" (their own self-check: is THIS EXACT decl
 * already an ancestor). */
bool
path_contains(const velo_ast_node_t **path, int depth,
              const velo_ast_node_t *node)
{
    for (int k = 0; k < depth; k++) {
        if (path[k] == node) {
            return true;
        }
    }
    return false;
}

/* Do @p a and @p b, resolved, spell one C shape? A List and a uniform tuple
 * do, by element; a generic struct by its own arguments; anything else by
 * type equality. Stricter than the mangled name, which erases a container's
 * element. */
static bool
inst_arg_same_shape(const struct velo_lang_type *a,
                    const struct velo_lang_type *b)
{
    a = tsubst_resolve(a);
    b = tsubst_resolve(b);
    if (a == NULL || b == NULL) {
        return a == b;
    }
    bool al = a->kind == VELO_LT_LIST ||
              (a->kind == VELO_LT_TUPLE && a->elem != NULL &&
               cg_tuple_positions_agree(a));
    bool bl = b->kind == VELO_LT_LIST ||
              (b->kind == VELO_LT_TUPLE && b->elem != NULL &&
               cg_tuple_positions_agree(b));
    if (al && bl) {
        return inst_arg_same_shape(a->elem, b->elem);
    }
    if (a->kind == VELO_LT_STRUCT && b->kind == VELO_LT_STRUCT) {
        return a->sdecl == b->sdecl && inst_arg_same_shape(a->elem, b->elem) &&
               inst_arg_same_shape(a->key, b->key);
    }
    return velo_lang_type_eq(a, b);
}

/* struct_copy_insts per declaration, for one outermost admission walk: a visit
 * must not re-run that AST walk. Past the row cap a lookup recomputes into the
 * last row. */
#define COPY_INST_ROWS 64
typedef struct {
    const velo_ast_node_t *sdecl;
    int count;
    const struct velo_lang_type *insts[VELO_CG_MAX_INSTS];
} copy_inst_row_t;
static copy_inst_row_t g_copy_inst_rows[COPY_INST_ROWS];
static int g_copy_inst_nrows;

static const copy_inst_row_t *
copy_insts_cached(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    for (int i = 0; i < g_copy_inst_nrows; i++) {
        if (g_copy_inst_rows[i].sdecl == sdecl) {
            return &g_copy_inst_rows[i];
        }
    }
    copy_inst_row_t *row = &g_copy_inst_rows[g_copy_inst_nrows < COPY_INST_ROWS
                                                 ? g_copy_inst_nrows++
                                                 : COPY_INST_ROWS - 1];
    row->sdecl = sdecl;
    row->count = struct_copy_insts(cg, sdecl, row->insts);
    return row;
}

/* Was a copy of @p sdecl minted for @p inst? Copies are minted per observed
 * instantiation, one per C name (an empty `List[G[List[int]]]` observes none,
 * and only the first of `G[List[int]]` and `G[List[P]]` is kept). */
static bool
struct_inst_minted(const cg_t *cg, const velo_ast_node_t *sdecl,
                   const struct velo_lang_type *inst)
{
    const copy_inst_row_t *row = copy_insts_cached(cg, sdecl);
    for (int k = 0; k < row->count; k++) {
        if (row->insts[k] != NULL && inst_arg_same_shape(row->insts[k], inst)) {
            return true;
        }
    }
    return false;
}

/* What the walks of ONE EMIT already proved, so a struct reached along many
 * paths, or asked about by many queries, is walked once. A false that walked
 * fields is final today: the one arm that recovers from a false (a container
 * field's flat arm falling to the minted arm) recovers only from a decline made
 * before any field was walked. A true may lean on any frame that answers
 * "already being checked, assume yes": a struct, sum or protocol on `path`, or
 * a signature on the fn-sig stack (fn_sig_crosses_boundary_ok). Each of those
 * frames, answering false, drops every entry recorded under it (all that can
 * lean on it). So once the outermost call returns, every entry left stands on
 * its own and stays for the rest of the emit: a true depends only on the
 * struct, its instantiation, g_chan_field_share and g_chan_field_counted
 * (part of the key), and the
 * minted instantiations it read are fixed for the emit. Owned here, grown on
 * demand (a failed growth records nothing, which costs a re-walk, never an
 * answer), and freed by cg_copy_walk_fini at the end of the emit, before the
 * tsubst arena that some `inst` pointers live in. */
typedef struct {
    const velo_ast_node_t *sdecl;
    const struct velo_lang_type *inst;
    bool chan_share;
    bool chan_counted;
    bool refuse;
    bool refuse_edge;
    bool refuse_conduits;
} copy_walked_t;
static copy_walked_t *g_copy_walked;
static int g_copy_walked_n;
static int g_copy_walked_cap;
static int g_copy_walk_nest;

/* @ref cg_copy_walk_fini (codegen_copy_internal.h). */
void
cg_copy_walk_fini(void)
{
    free(g_copy_walked);
    g_copy_walked = NULL;
    g_copy_walked_n = 0;
    g_copy_walked_cap = 0;
    g_copy_walk_nest = 0;
    g_copy_inst_nrows = 0;
    cg_refusal_walk_fini();
}

/* Record a proved true; on a failed growth record nothing. */
static void
copy_walked_add(const velo_ast_node_t *sdecl, const struct velo_lang_type *inst)
{
    if (g_copy_walked_n == g_copy_walked_cap) {
        int cap = g_copy_walked_cap > 0 ? g_copy_walked_cap * 2 : 64;
        copy_walked_t *grown =
            realloc(g_copy_walked, (size_t)cap * sizeof *grown);
        if (grown == NULL) {
            return;
        }
        g_copy_walked = grown;
        g_copy_walked_cap = cap;
    }
    g_copy_walked[g_copy_walked_n++] = (copy_walked_t){sdecl,
                                                       inst,
                                                       g_chan_field_share,
                                                       g_chan_field_counted,
                                                       g_refuse_handles,
                                                       g_refuse_edge_ok,
                                                       g_refuse_conduits};
}

/* The instantiation of the struct at each depth of the cycle-guard stack: a
 * different instantiation of a struct on the path is not a cycle (`R[Box[int]]`
 * under `R[int]`), so it is walked and the depth bound stops a divergent one.
 * Restored on the way out, so a fresh-stack query nested in a walk leaves the
 * outer entries intact. File-static, single-threaded like g_chan_field_share.
 */
static const struct velo_lang_type *g_path_insts[VELO_CG_MAX_STRUCT_COPY_DEPTH];

/* Each field of @p sdecl under @p inst copies: the body of
 * struct_decl_boundary_copyable_rec, with @p sdecl pushed at @p path[depth]. */
static bool
struct_field_boundary_copyable(const cg_t *cg, const velo_ast_node_t *sdecl,
                               const struct velo_lang_type *inst,
                               const velo_ast_node_t *f,
                               const velo_ast_node_t **path, int depth)
{
    cg_ctype_t ft = field_ctype(cg, sdecl, inst, f);
    /* a by-value `T | None` is a scalar pair: copied by value */
    if (ct_is_scalar(ft) || ft == CT_ENUM || ft == CT_STRING ||
        ft == CT_OPTIONAL) {
        return true;
    }
    if (g_refuse_handles && (ft == CT_FILE || ft == CT_SOCKET)) {
        /* Behind a protocol (DEC-ND-6): the value that holds a handle is
         * refused at run time before its copy runs, so the copy carries the
         * field bitwise and is reached only when the check found none. */
        return true;
    }
    if (g_refuse_handles && g_refuse_conduits &&
        (ft == CT_CHAN || ft == CT_SHARED)) {
        /* Behind a protocol on a channel element: refused per value before
         * the copy, which carries the pointer bitwise (see the File arm). */
        return true;
    }
    if (ft == CT_CHAN || ft == CT_SHARED || ft == CT_SERVED) {
        /* A `Chan` FIELD (the E1 cell), or a shared collection's handle
         * (the SHARED row copies Chan's cells): SHARED by pointer
         * exactly as a bare `Chan` spawn argument is
         * (chan_arg_shares_task_boundary) — the generated copy fn copies
         * the pointer, and the VM shares it too. Only on the edges INTO
         * a child (a spawn / sync-call argument, a method receiver): a
         * RESULT or a channel ELEMENT carrying a channel could outlive
         * the pool that owns it, so cg_crossing suspends the share there
         * (cg_chan_field_share_set) and the edge declines — the VM
         * refuses the spawned-result edge at run time (reject_conduit); on
         * a sync-call result it shares, and the native decline is merely
         * conservative. A channel ELEMENT shares a Chan field again, counted
         * (g_chan_field_counted: the envelope holds a reference). */
        if ((ft == CT_SHARED || ft == CT_SERVED) && g_chan_field_counted) {
            return false; /* a channel element counts only a Chan */
        }
        if (g_chan_field_share) {
            return true;
        }
        return false;
    }
    if (type_crosses_by_aligned_copy(field_type(sdecl, inst, f))) {
        /* An `Array`/`Tensor` FIELD: deep-copied by
         * velo_cgarray_copy into the destination arena — descriptor and
         * 64-aligned block alike, a view materialized. Asked THROUGH the
         * named predicate rather than as an inline `ft == CT_ARRAY`: this
         * and the spawn-arg funnel are the two sites the predicate exists
         * to keep from drifting apart, so reading it here is not
         * ceremony. */
        return true;
    }
    if (ft == CT_STRUCT) {
        const velo_ast_node_t *hs = field_struct(cg, sdecl, inst, f);
        if (hs != NULL && struct_is_extern_handle(hs)) {
            return true; /* an @extern handle SHARES by value */
        }
        /* A struct field: copyable iff its struct is (recursively) so — the
         * cycle/sharing-safe map-threaded copy handles the graph. A GENERIC
         * field struct is recursed under its own resolved instantiation. A
         * BARE-parameter arg (Box[T] where the field is `x: T` bound to a
         * concrete Box[int]) resolves through field_type directly; a
         * COMPOUND generic field (`left: Leaf[T]` under Pair[int]) needs
         * the field type's OWN args substituted — field_type /
         * tsubst_resolve only resolve a top-level var, so build the
         * concrete inst here by resolving each of the field type's args
         * under the ENCLOSING instantiation's substitution (Leaf[T] ->
         * Leaf[int]). A SELF-reference (Node[T].next: Node[T]) resolves the
         * same way but is already on `path`, so the cycle guard returns
         * copyable first. */
        const velo_ast_node_t *fs = field_struct(cg, sdecl, inst, f);
        const struct velo_lang_type *finst = NULL;
        if (fs != NULL && struct_decl_is_generic(fs)) {
            finst = field_type_resolved(sdecl, inst, f);
        }
        if (struct_decl_boundary_copyable_rec(cg, fs, finst, path, depth + 1)) {
            return true;
        }
        return false;
    }
    if (ft == CT_FUNC) {
        /* A FUNCTION-VALUE field (p35b): copied through the
         * signature's dispatcher (velo_cgclosure_copy_<m>___I___rec, threading
         * the struct's own seen-map -- a struct holding a function field
         * is always a GRAPH node, struct_is_graph_node) iff every lambda
         * of the signature copies. */
        bool refuse = g_refuse_handles;
        bool redge = g_refuse_edge_ok;
        g_refuse_handles = false; /* a lambda's captures are not walked */
        g_refuse_edge_ok = false;
        bool fn_ok =
            fn_sig_crosses_boundary_ok(cg, field_type_resolved(sdecl, inst, f));
        g_refuse_handles = refuse;
        g_refuse_edge_ok = redge;
        return fn_ok;
    }
    if (ft == CT_SUM || ft == CT_PROTOCOL) {
        /* A bare sum/protocol field (JL-S3). container_crosses_
         * boundary_ok_rec only recognises CONTAINER ctypes, so it is not
         * asked: the emitter's velo_cgproto_copy__rec threads the same
         * src->copy map across this edge that the List-element arm below
         * relies on, so the same recursive walk decides both — a
         * `JEntry{key, value: Json}`-shaped field crosses. */
        /* A sum's variants name no protocol frame, so a handle in one keeps
         * its decline: the refusal's wording is the protocol frame's. */
        bool refuse_sum = g_refuse_handles;
        bool redge_sum = g_refuse_edge_ok;
        if (ft == CT_SUM) {
            g_refuse_handles = false;
            g_refuse_edge_ok = false;
        }
        bool proto_ok = cgproto_type_boundary_copyable_rec(
            cg, field_type_resolved(sdecl, inst, f), path, depth + 1);
        g_refuse_handles = refuse_sum;
        g_refuse_edge_ok = redge_sum;
        return proto_ok;
    }
    /* A container field (`xs: List[T]`) resolves its element/value type
     * under the enclosing instantiation the same way (List[T] -> List[int]
     * / List[Point]), so a container of a scalar/str OR a STRUCT element in
     * a generic struct crosses — struct_needs_container_copy is inst-aware,
     * so the element struct's per-container copy helper is emitted. */
    const struct velo_lang_type *cft = field_type_resolved(sdecl, inst, f);
    /* A container's elements are not walked for a refusal: a handle inside
     * one keeps its decline. */
    bool refuse_saved = g_refuse_handles;
    bool redge_saved = g_refuse_edge_ok;
    g_refuse_handles = false;
    g_refuse_edge_ok = false;
    bool container_ok =
        container_crosses_boundary_ok_rec(cg, cft, path, depth + 1, true);
    g_refuse_handles = refuse_saved;
    g_refuse_edge_ok = redge_saved;
    if (container_ok) {
        return true;
    }
    /* Else the copy generator's helper, or a heterogeneous tuple's
     * `_copy[__rec]`, asked under the instantiation's substitution: a
     * nested `List[List[T]]` or a `Tuple[int, T]` resolves T at every
     * level, as the copy emitter (which binds the same) will. */
    struct tsubst_entry sub[2];
    int nsub = struct_inst_subst(sdecl, inst, sub);
    tsubst_saved_t save = tsubst_bind(sub, nsub);
    g_refuse_handles = false;
    g_refuse_edge_ok = false;
    bool minted = ctype_of_type(cft) == CT_TUPLE
                      ? cg_copy_tuple_field_ok(cg, cft, path, depth + 1)
                      : cg_copy_minted_field_ok(cg, cft, path, depth + 1);
    g_refuse_handles = refuse_saved;
    g_refuse_edge_ok = redge_saved;
    tsubst_restore(save);
    return minted;
}

/* Every field of @p sdecl copies. See struct_field_boundary_copyable. */
static bool
struct_fields_boundary_copyable(const cg_t *cg, const velo_ast_node_t *sdecl,
                                const struct velo_lang_type *inst,
                                const velo_ast_node_t **path, int depth)
{
    for (size_t i = 0; i < sdecl->items.count; i++) {
        if (!struct_field_boundary_copyable(
                cg, sdecl, inst, sdecl->items.items[i], path, depth)) {
            return false;
        }
    }
    return true;
}

/* @ref struct_decl_boundary_copyable, recursive: @p path is the stack of struct
 * decls currently being checked (a compile-time cycle guard). A struct field is
 * copyable iff ITS struct is recursively copyable; a struct already on the path
 * (a cycle: A.next -> A, or A <-> B, however many struct AND/OR cgproto edges
 * the loop passes through on the way) is assumed copyable — sound because
 * JL-S3 map-threads the copy across BOTH edge kinds uniformly
 * (struct_is_graph_node reads the cgproto edge exactly as it reads a struct
 * edge, via field_cgproto_type), so every cycle this analysis admits
 * terminates and shares at run time exactly as the struct-only cycle already
 * did before JL-S3. (JL-S1 declined a cgproto-crossed cycle here instead — see
 * docs/json-lowering-design.md DEC-JL-1/2 for why that was the honest answer
 * until the map was threaded.) A genuinely bad field is still found on its own
 * path and returns false, so the cycle terminates the recursion without
 * falsely admitting. */
static bool
struct_copyable_walk(const cg_t *cg, const velo_ast_node_t *sdecl,
                     const struct velo_lang_type *inst,
                     const velo_ast_node_t **path, int depth)
{
    if (sdecl == NULL || decl_is_extern(sdecl)) {
        return false; /* opaque @extern: no fields, no copy fn emitted */
    }
    if (g_refuse_handles && struct_decl_is_generic(sdecl)) {
        return false; /* a refusing satisfier is non-generic */
    }
    if (struct_decl_is_generic(sdecl) && inst == NULL) {
        /* A generic reached with no instantiation to resolve its fields under
         * (unbound type parameters) declines. A generic WITH an instantiation —
         * a single-inst one, OR a specific instantiation of a MULTI generic (a
         * multi generic FIELD arrives here with a non-NULL `finst` from
         * field_type, e.g. Box[int]) — proceeds: its fields resolve under that
         * inst, and its per-instantiation copy fn (emit_copy_cname,
         * name-mangled to match the field's C type) is emitted, so the
         * enclosing struct's field-copy call resolves. */
        return false;
    }
    if (inst != NULL && !type_is_concrete(inst)) {
        return false; /* an argument no enclosing bind resolves */
    }
    if (inst != NULL && !struct_inst_minted(cg, sdecl, inst)) {
        return false;
    }
    for (int k = 0; k < depth; k++) {
        if (path[k] == sdecl && inst_arg_same_shape(g_path_insts[k], inst)) {
            /* cycle: already on the path, assume copyable -- except under a
             * refusal walk, whose check recurses along the data and would
             * not stop on a cyclic value */
            return !g_refuse_handles;
        }
    }
    for (int k = 0; k < g_copy_walked_n; k++) {
        if (g_copy_walked[k].sdecl == sdecl &&
            g_copy_walked[k].chan_share == g_chan_field_share &&
            g_copy_walked[k].chan_counted == g_chan_field_counted &&
            g_copy_walked[k].refuse == g_refuse_handles &&
            g_copy_walked[k].refuse_edge == g_refuse_edge_ok &&
            g_copy_walked[k].refuse_conduits == g_refuse_conduits &&
            inst_arg_same_shape(g_copy_walked[k].inst, inst)) {
            return true;
        }
    }
    if (depth >= VELO_CG_MAX_STRUCT_COPY_DEPTH) {
        return false; /* pathological distinct-type nesting: box */
    }
    path[depth] = sdecl;
    const struct velo_lang_type *saved = g_path_insts[depth];
    g_path_insts[depth] = inst;
    int mark = g_copy_walked_n;
    bool ok = struct_fields_boundary_copyable(cg, sdecl, inst, path, depth);
    g_path_insts[depth] = saved;
    if (!ok) {
        g_copy_walked_n = mark; /* any of them may have leaned on this frame */
    } else {
        copy_walked_add(sdecl, inst);
    }
    return ok;
}

/* The one way into struct_copyable_walk: the outermost call, across every
 * nested fresh-stack query, owns the instantiation cache; the walk's memo
 * outlives it (g_copy_walked). */
bool
struct_decl_boundary_copyable_rec(const cg_t *cg, const velo_ast_node_t *sdecl,
                                  const struct velo_lang_type *inst,
                                  const velo_ast_node_t **path, int depth)
{
    g_copy_walk_nest++;
    bool ok = struct_copyable_walk(cg, sdecl, inst, path, depth);
    if (--g_copy_walk_nest == 0) {
        g_copy_inst_nrows = 0;
    }
    return ok;
}

/* @ref struct_decl_boundary_copyable, threaded: the generic-instantiation
 * loop, taking the SHARED `path`/`depth` cycle-guard stack instead of a fresh
 * one per instantiation (JL-S1) — this is what lets a PROTOCOL walk
 * (protocol_decl_boundary_copyable_rec) check a generic satisfying struct on
 * the same stack the protocol decl itself is on, so a satisfier that reaches
 * back to the protocol through a List[<protocol>] field is caught by the
 * cycle guard rather than re-walked from a fresh depth 0. A sum's variants
 * are always concrete (a variant name resolves to one struct, never a
 * generic), so sum_decl_boundary_copyable_rec calls
 * struct_decl_boundary_copyable_rec directly with `inst == NULL` and never
 * needs this helper. */
bool
struct_decl_boundary_copyable_insts_rec(const cg_t *cg,
                                        const velo_ast_node_t *sdecl,
                                        const velo_ast_node_t **path, int depth)
{
    if (sdecl != NULL && struct_decl_is_generic(sdecl)) {
        /* A monomorphized generic struct crosses a boundary as its concrete
         * instantiation(s), one name-mangled struct + copy fn per instantiation
         * (emit_copy_cname). It is copyable iff EVERY instantiation is — each
         * checked under its own substitution (field types resolve via the
         * inst), mirroring struct_is_native's multi branch. A generic with a
         * STRUCT / CONTAINER field is a GRAPH node under that instantiation and
         * lowers a per-inst __rec worker (the graph-copy machinery is threaded
         * per inst: emit_native_struct_copy_one binds g_tsubst, and the
         * rec-proto / header gate judge graph-ness per inst too). An
         * uninstantiated generic emits nothing, so it cannot cross. */
        const struct velo_lang_type *insts[VELO_CG_MAX_INSTS];
        int count;
        if (struct_is_multi(cg, sdecl)) {
            count = collect_struct_insts(cg, sdecl, insts);
            if (count < 1) {
                return false; /* uninstantiated, or > VELO_CG_MAX_INSTS */
            }
        } else {
            insts[0] = struct_single_inst(cg, sdecl);
            if (insts[0] == NULL) {
                return false; /* uninstantiated: emits nothing */
            }
            count = 1;
        }
        for (int k = 0; k < count; k++) {
            if (!struct_decl_boundary_copyable_rec(cg, sdecl, insts[k], path,
                                                   depth)) {
                return false;
            }
        }
        return true;
    }
    return struct_decl_boundary_copyable_rec(cg, sdecl, NULL, path, depth);
}

bool
struct_decl_boundary_copyable(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    const velo_ast_node_t *path[VELO_CG_MAX_STRUCT_COPY_DEPTH];
    return struct_decl_boundary_copyable_insts_rec(cg, sdecl, path, 0);
}

/* @ref struct_type_copyable_path_ok (codegen_copy_internal.h). */
bool
struct_type_copyable_path_ok(const cg_t *cg, const struct velo_lang_type *t,
                             const velo_ast_node_t **path, int depth)
{
    t = tsubst_resolve(t);
    const velo_ast_node_t *sd = nominal_decl(t);
    if (sd == NULL || !struct_decl_is_generic(sd)) {
        return struct_decl_boundary_copyable_rec(cg, sd, NULL, path, depth);
    }
    /* `G[T]` under an enclosing struct's bind: its own args resolved */
    return struct_decl_boundary_copyable_rec(cg, sd, tsubst_deep(t), path,
                                             depth);
}

/* @ref struct_type_boundary_copyable (codegen_copy_internal.h). */
bool
struct_type_boundary_copyable(const cg_t *cg, const struct velo_lang_type *t)
{
    const velo_ast_node_t *path[VELO_CG_MAX_STRUCT_COPY_DEPTH];
    return struct_type_copyable_path_ok(cg, t, path, 0);
}

/* One level of struct_type_moves_handles. @p seen / @p seen_insts hold every
 * (struct, instantiation) walked so far and are never popped: a cycle ends, a
 * shared struct is walked once, and a repeat answers true because the first
 * visit's answer already counts. A generic is walked under its instantiation
 * @p inst (NULL for a non-generic). A nested struct that copies needs no move;
 * every other non-handle field must copy alone, which is what refuses a handle
 * inside a container, a sum or a tuple. */
static bool
struct_moves_handles_walk(const cg_t *cg, const velo_ast_node_t *sdecl,
                          const struct velo_lang_type *inst,
                          const velo_ast_node_t **seen,
                          const struct velo_lang_type **seen_insts, int *nseen,
                          bool *has_handle)
{
    if (sdecl == NULL || decl_is_extern(sdecl)) {
        return false;
    }
    if (struct_decl_is_generic(sdecl) &&
        (inst == NULL || !type_is_concrete(inst) ||
         !struct_inst_minted(cg, sdecl, inst))) {
        return false;
    }
    for (int k = 0; k < *nseen; k++) {
        if (seen[k] == sdecl && inst_arg_same_shape(seen_insts[k], inst)) {
            return true;
        }
    }
    if (*nseen >= VELO_CG_MAX_STRUCT_COPY_DEPTH) {
        return false;
    }
    seen[*nseen] = sdecl;
    seen_insts[(*nseen)++] = inst;
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        cg_ctype_t ft = field_ctype(cg, sdecl, inst, f);
        if (ft == CT_SOCKET || ft == CT_FILE) {
            *has_handle = true;
            continue;
        }
        if (ft == CT_STRUCT) {
            const struct velo_lang_type *t =
                field_type_resolved(sdecl, inst, f);
            if (struct_type_crosses_boundary_ok(cg, t)) {
                continue;
            }
            const velo_ast_node_t *fs = field_struct(cg, sdecl, inst, f);
            const struct velo_lang_type *finst =
                fs != NULL && struct_decl_is_generic(fs) ? tsubst_deep(t)
                                                         : NULL;
            if (!struct_moves_handles_walk(cg, fs, finst, seen, seen_insts,
                                           nseen, has_handle)) {
                return false;
            }
            continue;
        }
        /* A fresh path: nothing here is on the copy walk's stack, and naming
         * this struct there would answer a `List[Conn]` field as a cycle. */
        const velo_ast_node_t *copy_path[VELO_CG_MAX_STRUCT_COPY_DEPTH];
        const struct velo_lang_type *saved = g_path_insts[0];
        copy_path[0] = NULL;
        g_path_insts[0] = NULL;
        bool ok =
            struct_field_boundary_copyable(cg, sdecl, inst, f, copy_path, 0);
        g_path_insts[0] = saved;
        if (!ok) {
            return false;
        }
    }
    return true;
}

/* @ref struct_type_moves_handles (codegen_copy_internal.h). */
bool
struct_type_moves_handles(const cg_t *cg, const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    const velo_ast_node_t *sd = nominal_decl(t);
    return sd != NULL &&
           struct_inst_moves_handles(
               cg, sd, struct_decl_is_generic(sd) ? tsubst_deep(t) : NULL);
}

/* @ref struct_inst_moves_handles (codegen_copy_internal.h). */
bool
struct_inst_moves_handles(const cg_t *cg, const velo_ast_node_t *sdecl,
                          const struct velo_lang_type *inst)
{
    const velo_ast_node_t *seen[VELO_CG_MAX_STRUCT_COPY_DEPTH];
    const struct velo_lang_type *seen_insts[VELO_CG_MAX_STRUCT_COPY_DEPTH];
    int nseen = 0;
    bool has_handle = false;
    bool prev = cg_chan_field_share_set(false);
    /* The walk asks struct_inst_minted, whose instantiation cache only the
     * outermost copy walk clears: enter that nest so this one clears it too.
     * The copy walk's memo (g_copy_walked) outlives the nest; leave it. */
    g_copy_walk_nest++;
    bool ok = struct_moves_handles_walk(cg, sdecl, inst, seen, seen_insts,
                                        &nseen, &has_handle);
    if (--g_copy_walk_nest == 0) {
        g_copy_inst_nrows = 0;
    }
    (void)cg_chan_field_share_set(prev);
    return ok && has_handle;
}

/* @ref struct_decl_moves_handles (codegen_copy_internal.h). */
bool
struct_decl_moves_handles(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    if (sdecl == NULL || sdecl->kind != VELO_AST_STRUCT_DECL) {
        return false;
    }
    const struct velo_lang_type *insts[VELO_CG_MAX_INSTS];
    int count = struct_copy_insts(cg, sdecl, insts);
    for (int k = 0; k < count; k++) {
        if (struct_inst_moves_handles(cg, sdecl, insts[k])) {
            return true;
        }
    }
    return false;
}

/* @ref program_has_handle_moves (codegen_copy_internal.h). */
bool
program_has_handle_moves(const cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL &&
            struct_decl_moves_handles(cg, d)) {
            return true;
        }
    }
    return cg->native_has_sockets && program_has_tls(cg);
}

/* @ref struct_type_crosses_boundary_ok (codegen_copy_internal.h). */
bool
struct_type_crosses_boundary_ok(const cg_t *cg, const struct velo_lang_type *t)
{
    const velo_ast_node_t *sd = nominal_decl(tsubst_resolve(t));
    return sd != NULL && (sd->flag || struct_type_boundary_copyable(cg, t));
}

/* @ref cg_type_holds_handle, recursive: @p path is the cycle-guard stack of
 * struct decls (and sum / protocol decls) on the walk, @p dyn the number of
 * PROTOCOLS crossed so far, @p top whether @p t is the walk's own root (a
 * bare File / Socket root is a MOVE, not a nested handle). It follows what
 * the checker's crossing walk (typecheck_annot_reach.c's tls_reach) follows: a
 * struct's fields (a GENERIC struct under its own instance), a sum's variant
 * structs, a fallible value's ok half and error struct / sum, a List / Set /
 * Dict element, a tuple position, a protocol's satisfiers. A shape this walk
 * cannot resolve (an unfindable variant, a generic struct met again as
 * another instance, a depth past the guard) answers false: a miss is a
 * decline kept, never a belt asserted wrongly. */
static bool type_holds_handle_rec(const cg_t *cg,
                                  const struct velo_lang_type *t,
                                  const velo_ast_node_t **path, int depth,
                                  unsigned dyn, bool top, bool want_dyn);

/* Do the fields of struct decl @p sd (under instance @p inst, NULL for a
 * non-generic struct or a bare variant) hold a handle? Pushes @p sd on
 * @p path at @p depth itself; a decl already on the path answers false. */
static bool
struct_fields_hold_handle(const cg_t *cg, const velo_ast_node_t *sd,
                          const struct velo_lang_type *inst,
                          const velo_ast_node_t **path, int depth, unsigned dyn,
                          bool want_dyn)
{
    if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL ||
        depth >= VELO_CG_MAX_STRUCT_COPY_DEPTH ||
        path_contains(path, depth, sd) || struct_is_extern_handle(sd)) {
        return false; /* an @extern handle is opaque, as in the checker */
    }
    path[depth] = sd;
    for (size_t i = 0; i < sd->items.count; i++) {
        if (type_holds_handle_rec(cg, field_type(sd, inst, sd->items.items[i]),
                                  path, depth + 1, dyn, false, want_dyn)) {
            return true;
        }
    }
    return false;
}

/* The variant structs of sum decl @p sumd (each a bare struct name: no
 * instantiation, so a generic variant is walked with inst == NULL). */
static bool
sum_variants_hold_handle(const cg_t *cg, const velo_ast_node_t *sumd,
                         const velo_ast_node_t **path, int depth, unsigned dyn,
                         bool want_dyn)
{
    if (sumd == NULL || sumd->kind != VELO_AST_SUM_DECL ||
        depth + 1 >= VELO_CG_MAX_STRUCT_COPY_DEPTH ||
        path_contains(path, depth, sumd)) {
        return false;
    }
    path[depth] = sumd;
    for (size_t i = 0; i < sumd->items.count; i++) {
        const velo_ast_node_t *v = sumd->items.items[i];
        if (struct_fields_hold_handle(
                cg, find_struct_by_name(cg, v->mod_id, v->text, v->text_len),
                NULL, path, depth + 1, dyn, want_dyn)) {
            return true;
        }
    }
    return false;
}

static bool
type_holds_handle_rec(const cg_t *cg, const struct velo_lang_type *t,
                      const velo_ast_node_t **path, int depth, unsigned dyn,
                      bool top, bool want_dyn)
{
    if (t == NULL || depth >= VELO_CG_MAX_STRUCT_COPY_DEPTH) {
        return false;
    }
    switch (t->kind) {
    case VELO_LT_FILE:
    case VELO_LT_SOCKET:
        return !top && (dyn > 0) == want_dyn;
    case VELO_LT_LIST:
    case VELO_LT_SET:
        return type_holds_handle_rec(cg, t->elem, path, depth, dyn, false,
                                     want_dyn);
    case VELO_LT_DICT:
        return type_holds_handle_rec(cg, t->key, path, depth, dyn, false,
                                     want_dyn) ||
               type_holds_handle_rec(cg, t->elem, path, depth, dyn, false,
                                     want_dyn);
    case VELO_LT_TUPLE:
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (type_holds_handle_rec(cg, t->elems[i], path, depth, dyn, false,
                                      want_dyn)) {
                return true;
            }
        }
        return false;
    case VELO_LT_ERRUNION: {
        /* The ok half crosses as it would alone (a bare handle ok half is a
         * MOVE: `top` rides through); the error half is a deep-copied error
         * struct or sum whose members are walked like any copied value's. */
        if (type_holds_handle_rec(cg, t->elem, path, depth, dyn, top,
                                  want_dyn)) {
            return true;
        }
        const velo_ast_node_t *ed = t->sdecl;
        if (ed == NULL) {
            return false;
        }
        return ed->kind == VELO_AST_SUM_DECL
                   ? sum_variants_hold_handle(cg, ed, path, depth, dyn,
                                              want_dyn)
                   : struct_fields_hold_handle(cg, ed, NULL, path, depth, dyn,
                                               want_dyn);
    }
    case VELO_LT_SUM:
        return sum_variants_hold_handle(cg, t->sdecl, path, depth, dyn,
                                        want_dyn);
    case VELO_LT_STRUCT:
        return struct_fields_hold_handle(
            cg, t->sdecl, t->sdecl != NULL && t->sdecl->c != NULL ? t : NULL,
            path, depth, dyn, want_dyn);
    case VELO_LT_PROTOCOL: {
        const velo_ast_node_t *pd = t->sdecl;
        if (!want_dyn || pd == NULL || path_contains(path, depth, pd)) {
            return false; /* the open implementor set is the VM's, not the
                           * checker's (DEC-741 (a)) */
        }
        if (depth + 1 >= VELO_CG_MAX_STRUCT_COPY_DEPTH) {
            return false;
        }
        path[depth] = pd;
        for (size_t i = 0; i < cg->prog->items.count; i++) {
            const velo_ast_node_t *s = cg->prog->items.items[i];
            if (s->kind != VELO_AST_STRUCT_DECL ||
                !struct_satisfies_protocol(s, pd) ||
                struct_decl_is_generic(s) ||
                path_contains(path, depth + 1, s)) {
                continue;
            }
            path[depth + 1] = s;
            for (size_t k = 0; k < s->items.count; k++) {
                if (type_holds_handle_rec(
                        cg, field_type(s, NULL, s->items.items[k]), path,
                        depth + 2, dyn + 1, false, want_dyn)) {
                    return true;
                }
            }
        }
        return false;
    }
    default:
        return false;
    }
}

/* @ref cg_type_holds_handle. */
bool
cg_type_holds_handle(const cg_t *cg, const struct velo_lang_type *t,
                     bool behind_protocol)
{
    const velo_ast_node_t *path[VELO_CG_MAX_STRUCT_COPY_DEPTH];
    return type_holds_handle_rec(cg, t, path, 0, 0, true, behind_protocol);
}

/* Can a value of type @p t hold an `@extern` handle? True for what the walk
 * cannot see through: a miss would free a live session. */
static bool
type_may_hold_extern(const cg_t *cg, const struct velo_lang_type *t,
                     const velo_ast_node_t **path, int depth)
{
    t = tsubst_resolve(t);
    if (t == NULL || depth >= VELO_CG_MAX_STRUCT_COPY_DEPTH) {
        return true;
    }
    switch (t->kind) {
    case VELO_LT_INT:
    case VELO_LT_FLOAT:
    case VELO_LT_BOOL:
    case VELO_LT_NONE:
    case VELO_LT_STRING:
    case VELO_LT_CHAR:
    case VELO_LT_BYTES:
    case VELO_LT_ENUM:
    case VELO_LT_RANGE:
    case VELO_LT_ARRAY:
    case VELO_LT_FILE:
    case VELO_LT_SOCKET:
    case VELO_LT_FUNC: /* a capture holds no TlsConn: the checker */
        return false;
    case VELO_LT_LIST:
    case VELO_LT_SET:
        return type_may_hold_extern(cg, t->elem, path, depth);
    case VELO_LT_DICT:
        return type_may_hold_extern(cg, t->key, path, depth) ||
               type_may_hold_extern(cg, t->elem, path, depth);
    case VELO_LT_TUPLE:
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (type_may_hold_extern(cg, t->elems[i], path, depth)) {
                return true;
            }
        }
        return false;
    case VELO_LT_ERRUNION:
    case VELO_LT_SUM:
    case VELO_LT_STRUCT: {
        const velo_ast_node_t *d = t->sdecl;
        if (t->kind == VELO_LT_ERRUNION &&
            type_may_hold_extern(cg, t->elem, path, depth)) {
            return true;
        }
        if (d == NULL) {
            return t->kind != VELO_LT_ERRUNION;
        }
        if (path_contains(path, depth, d)) {
            return d->c != NULL; /* perhaps another instance */
        }
        path[depth] = d;
        if (d->kind == VELO_AST_SUM_DECL) {
            for (size_t i = 0; i < d->items.count; i++) {
                const velo_ast_node_t *v = d->items.items[i];
                const velo_ast_node_t *vs =
                    find_struct_by_name(cg, v->mod_id, v->text, v->text_len);
                if (vs == NULL || vs->c != NULL ||
                    struct_is_extern_handle(vs)) {
                    return true;
                }
                for (size_t k = 0; k < vs->items.count; k++) {
                    if (type_may_hold_extern(
                            cg, field_type(vs, NULL, vs->items.items[k]), path,
                            depth + 1)) {
                        return true;
                    }
                }
            }
            return false;
        }
        if (struct_is_extern_handle(d)) {
            return true;
        }
        for (size_t i = 0; i < d->items.count; i++) {
            if (type_may_hold_extern(
                    cg,
                    field_type(d, d->c != NULL ? t : NULL, d->items.items[i]),
                    path, depth + 1)) {
                return true;
            }
        }
        return false;
    }
    default:
        return true;
    }
}

/* Can a value of type @p t reach a pool-owned handle? True for what the walk
 * cannot see through: a miss would free a live channel. A function value
 * answers false because the checker refuses a capture of a Chan or a shared
 * handle; a future because no result holding one crosses an await. */
static bool
type_may_hold_pool_handle(const cg_t *cg, const struct velo_lang_type *t,
                          const velo_ast_node_t **path, int depth)
{
    t = tsubst_resolve(t);
    if (t == NULL || depth >= VELO_CG_MAX_STRUCT_COPY_DEPTH) {
        return true;
    }
    switch (t->kind) {
    case VELO_LT_INT:
    case VELO_LT_FLOAT:
    case VELO_LT_BOOL:
    case VELO_LT_NONE:
    case VELO_LT_STRING:
    case VELO_LT_CHAR:
    case VELO_LT_BYTES:
    case VELO_LT_ENUM:
    case VELO_LT_RANGE:
    case VELO_LT_ARRAY:
    case VELO_LT_FILE:
    case VELO_LT_SOCKET:
    case VELO_LT_HANDLE:
    case VELO_LT_FUNC:
    case VELO_LT_FUTURE:
        return false;
    case VELO_LT_CHAN:
    case VELO_LT_SHARED_DICT:
    case VELO_LT_SHARED_SET:
    case VELO_LT_SHARED_LIST:
    case VELO_LT_SERVED_DICT:
        return true;
    case VELO_LT_LIST:
    case VELO_LT_SET:
        return type_may_hold_pool_handle(cg, t->elem, path, depth);
    case VELO_LT_DICT:
        return type_may_hold_pool_handle(cg, t->key, path, depth) ||
               type_may_hold_pool_handle(cg, t->elem, path, depth);
    case VELO_LT_TUPLE:
        if (t->elems == NULL) {
            return type_may_hold_pool_handle(cg, t->elem, path, depth);
        }
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (type_may_hold_pool_handle(cg, t->elems[i], path, depth)) {
                return true;
            }
        }
        return false;
    case VELO_LT_ERRUNION:
    case VELO_LT_SUM:
    case VELO_LT_STRUCT: {
        const velo_ast_node_t *d = t->sdecl;
        if (t->kind == VELO_LT_ERRUNION &&
            type_may_hold_pool_handle(cg, t->elem, path, depth)) {
            return true;
        }
        if (d == NULL) {
            return t->kind != VELO_LT_ERRUNION;
        }
        if (path_contains(path, depth, d)) {
            return d->c != NULL; /* perhaps another instance */
        }
        path[depth] = d;
        if (d->kind == VELO_AST_SUM_DECL) {
            for (size_t i = 0; i < d->items.count; i++) {
                const velo_ast_node_t *v = d->items.items[i];
                const velo_ast_node_t *vs =
                    find_struct_by_name(cg, v->mod_id, v->text, v->text_len);
                if (vs == NULL || vs->c != NULL) {
                    return true;
                }
                for (size_t k = 0; k < vs->items.count; k++) {
                    if (type_may_hold_pool_handle(
                            cg, field_type(vs, NULL, vs->items.items[k]), path,
                            depth + 1)) {
                        return true;
                    }
                }
            }
            return false;
        }
        for (size_t i = 0; i < d->items.count; i++) {
            if (type_may_hold_pool_handle(
                    cg,
                    field_type(d, d->c != NULL ? t : NULL, d->items.items[i]),
                    path, depth + 1)) {
                return true;
            }
        }
        return false;
    }
    default:
        return true;
    }
}

/* @ref cg_type_may_hold_pool_handle (codegen_copy_internal.h). */
bool
cg_type_may_hold_pool_handle(const cg_t *cg, const struct velo_lang_type *t)
{
    const velo_ast_node_t *path[VELO_CG_MAX_STRUCT_COPY_DEPTH];
    return type_may_hold_pool_handle(cg, t, path, 0);
}

/* @ref cg_result_keeps_sessions. */
bool
cg_result_keeps_sessions(const cg_t *cg, const struct velo_lang_type *t)
{
    if (!cg->native_has_sockets || !program_has_tls(cg)) {
        return false;
    }
    const velo_ast_node_t *path[VELO_CG_MAX_STRUCT_COPY_DEPTH];
    return type_may_hold_extern(cg, t, path, 0);
}

/* The aliasable (struct / sum / protocol / function) positions of tuple @p tt,
 * NESTED tuples included: a nested tuple's own copy re-mints its
 * struct independently of the outer's, so two structs on different levels
 * alias just like two on one level. Container positions are
 * tallied in @p *containers instead -- EVERY container position, copying or
 * not (a non-copying one is refused separately by
 * tuple_container_positions_cross_ok): the shape's `___I___copy` threads ONE
 * seen-map through all of them, so `(xs, 1, xs)` stays one list
 * and any number of container positions count as ONE aliasable group. That
 * group still aliases with a struct / function / sum position (the struct copy
 * runs its own map: a list reached through both would split), which
 * tuple_crosses_boundary_ok refuses. */
static int
tuple_aliasable_count(const struct velo_lang_type *tt, int *containers)
{
    int aliasable = 0;
    for (uint32_t i = 0; i < tt->nelems; i++) {
        const struct velo_lang_type *pos = tsubst_resolve(tt->elems[i]);
        cg_ctype_t pct = ctype_of_type(pos);
        if (container_c_type(pct) != NULL) {
            (*containers)++;
        } else if (pct == CT_STRUCT || pct == CT_SUM || pct == CT_PROTOCOL ||
                   pct == CT_FUNC) {
            /* A function value is a record pointer: two
             * positions may name one record, the struct's aliasing exactly. */
            aliasable++;
        } else if (pct == CT_TUPLE && pos->elems != NULL) {
            aliasable += tuple_aliasable_count(pos, containers);
        }
    }
    return aliasable;
}

/* Every FUNCTION and SUM / PROTOCOL position of tuple @p tt (nested tuples
 * included) crosses natively (read by both the shape's `___I___copy` and its
 * `___I___copy___I___rec`): a signature passes fn_sig_crosses_boundary_ok, a
 * sum cgproto_elem_type_crosses_boundary_ok. The shape's per-position
 * `___I___copy` (codegen_eq.c) hands a function position to
 * velo_cgclosure_copy_<m>, which must never meet a record whose lambda has no
 * copy, and leaves a sum with no copy raw -- this is the admission that keeps a
 * crossing from either, the tuple twin of the struct-field and
 * container-element arms. */
static bool
tuple_ref_positions_cross_ok(const cg_t *cg, const struct velo_lang_type *tt)
{
    for (uint32_t i = 0; i < tt->nelems; i++) {
        const struct velo_lang_type *pos = tsubst_resolve(tt->elems[i]);
        cg_ctype_t pct = ctype_of_type(pos);
        if (pct == CT_FUNC && !fn_sig_crosses_boundary_ok(cg, pos)) {
            return false;
        }
        if (ct_is_cgproto(pct) &&
            !cgproto_elem_type_crosses_boundary_ok(cg, pos)) {
            return false;
        }
        if (pct == CT_TUPLE && pos->elems != NULL &&
            !tuple_ref_positions_cross_ok(cg, pos)) {
            return false;
        }
    }
    return true;
}

/* Every CONTAINER position of tuple @p tt (nested tuples included) deep- copies
 * in the shape's `___I___copy` / `___I___copy___I___rec` (tup_pos_copies): a
 * flat leaf container by its runtime dup, a nested one by the minted copy
 * generator's helper (codegen_copy.c). A position with no such copy (a Dict of
 * str values, whose dup copies the value slots raw) is left uncopied there, so
 * a crossing of its shape must decline rather than hand the child the source
 * arena's container.
 * */
static bool
tuple_container_positions_cross_ok(const cg_t *cg,
                                   const struct velo_lang_type *tt)
{
    for (uint32_t i = 0; i < tt->nelems; i++) {
        const struct velo_lang_type *pos = tsubst_resolve(tt->elems[i]);
        cg_ctype_t pct = ctype_of_type(pos);
        if (container_c_type(pct) != NULL && !tup_pos_copies(cg, pos)) {
            return false;
        }
        if (pct == CT_TUPLE && pos->elems != NULL &&
            !tuple_container_positions_cross_ok(cg, pos)) {
            return false;
        }
    }
    return true;
}

/* Does tuple @p tt hold a handle (ct_is_handle) at any position, nested
 * tuples included? A Chan position does not count under a counted
 * channel-element query (the tuple's copy shares it, counted). */
static bool
tuple_holds_handle(const struct velo_lang_type *tt)
{
    for (uint32_t i = 0; i < tt->nelems; i++) {
        const struct velo_lang_type *pos = tsubst_resolve(tt->elems[i]);
        cg_ctype_t pct = ctype_of_type(pos);
        bool handle =
            ct_is_handle(pct) && !(pct == CT_CHAN && g_chan_field_counted);
        if (handle || (pct == CT_TUPLE && pos->elems != NULL &&
                       tuple_holds_handle(pos))) {
            return true;
        }
    }
    return false;
}

static bool
tuple_crosses_boundary(const cg_t *cg, const struct velo_lang_type *tt,
                       bool handles_ok)
{
    tt = tsubst_resolve(tt);
    if (tt == NULL || tt->kind != VELO_LT_TUPLE || tt->elems == NULL) {
        return false;
    }
    if (!handles_ok && tuple_holds_handle(tt)) {
        return false;
    }
    int containers = 0;
    int aliasable = tuple_aliasable_count(tt, &containers);
    return aliasable + (containers > 0 ? 1 : 0) <= 1 &&
           tuple_ref_positions_cross_ok(cg, tt) &&
           tuple_container_positions_cross_ok(cg, tt);
}

/* @ref tuple_crosses_boundary_ok (codegen_copy_internal.h). */
bool
tuple_crosses_boundary_ok(const cg_t *cg, const struct velo_lang_type *tt)
{
    return tuple_crosses_boundary(cg, tt, /*handles_ok=*/false);
}

/* @ref tuple_crosses_boundary_to_callee_ok (codegen_copy_internal.h). */
bool
tuple_crosses_boundary_to_callee_ok(const cg_t *cg,
                                    const struct velo_lang_type *tt)
{
    return tuple_crosses_boundary(cg, tt, /*handles_ok=*/true);
}

/* @ref cg_array_dtype_name (codegen_copy_internal.h). */
const char *
cg_array_dtype_name(const struct velo_lang_type *t)
{
    const struct velo_lang_type *rt = tsubst_resolve(t);
    if (rt == NULL || ctype_of_type(rt) != CT_ARRAY) {
        return NULL;
    }
    return velo_dtype_name((velo_dtype_t)rt->dtype);
}

/* The DECL-level half of struct_crosses_boundary_ok, for a caller that has only
 * the struct's TYPE (no AST value node) — the async-boundary EU-payload namer
 * (ct_token_buf's CT_STRUCT arm) is exactly such a caller: it names a fallible
 * task's OK-half typedef before any value expression exists to ask
 * struct_crosses_boundary_ok about. ONE predicate, so the two cannot drift
 * apart on which structs a boundary admits. Declared (non- static) in
 * codegen_copy_internal.h: every other caller still goes through
 * struct_crosses_boundary_ok itself. */
static bool
struct_decl_crosses_boundary_ok(const cg_t *cg, const velo_ast_node_t *sdecl)
{
    if (sdecl == NULL) {
        return false;
    }
    if (sdecl->flag) {
        /* An `@extern` handle crosses AS the pointer (C owns the
         * pointee; byref_copy_kind classifies it ARG_COPY_NONE) — the
         * same value the VM shares. */
        return true;
    }
    return struct_decl_boundary_copyable(cg, sdecl);
}

/* The signatures fn_sig_crosses_boundary_ok is currently asking about (a
 * lambda capturing a function value of its own signature -- `compose` --
 * re-enters the question for the same registry index). A signature on the
 * stack is answered true: its capture copies through the same per-signature
 * dispatcher the outer crossing calls, so the cycle is the copy's own
 * recursion, terminated by the record's seen-map exactly as a struct graph
 * node's is. Depth-bounded like struct_decl_boundary_copyable's path stack;
 * past the bound the walk refuses (a decline, never a mislowering). */
#define FN_SIG_CROSS_DEPTH 16
static int g_fn_sig_cross_stack[FN_SIG_CROSS_DEPTH];
static int g_fn_sig_cross_depth;

/* @ref capture_type_crosses_boundary_ok (codegen_copy_internal.h): the
 * per-class copyability a crossing record's capture needs, read off the
 * capture's STATIC type -- the same predicates the struct-field walk reads for
 * a field of that class (a closure IS a struct of its captures, §3.1). A handle
 * or a conduit never reaches here: the checker refuses the lambda. */
bool
capture_type_crosses_boundary_ok(const cg_t *cg, const struct velo_lang_type *t)
{
    const struct velo_lang_type *rt = tsubst_resolve(t);
    if (rt == NULL) {
        return false;
    }
    cg_ctype_t ct = ctype_of_type(rt);
    if (ct_is_scalar(ct) || ct == CT_ENUM || ct == CT_STRING) {
        return true;
    }
    if (type_crosses_by_aligned_copy(rt)) {
        return true; /* velo_cgarray_copy, THE one Array crossing copy */
    }
    switch (ct) {
    case CT_STRUCT:
        return struct_type_crosses_boundary_ok(cg, rt);
    case CT_SUM:
    case CT_PROTOCOL:
        return cgproto_elem_type_crosses_boundary_ok(cg, rt);
    case CT_LIST_I64:
    case CT_SET_I64:
    case CT_SET_STR:
    case CT_SET_STRUCT:
    case CT_DICT_SI:
    case CT_DICT_II:
    case CT_DICT_STRUCT: {
        /* A container no flat runtime dup copies (`List[List[int]]`,
         * `Dict[str, str]`, a container of containers of
         * structs) copies through the minted copy generator's
         * CROSSING helper (codegen_copy.c) under the record copy's
         * seen-map, so an inner object reached twice copies once -- the
         * crossing table's container order (cg_container_copy_kind). */
        return container_crosses_boundary_ok(cg, rt) ||
               cg_copy_minted_ok(cg, rt, CG_COPY_CROSSING);
    }
    case CT_TUPLE: {
        /* A tuple capture copies through the shape's `___I___copy___I___rec`
         * with the record copy's seen-map, so a struct / record reached both
         * inside the tuple and through another capture of the closure copies
         * ONCE, as the VM's cow_map keeps it (`p.bump() * 100 + t[0].k`: 202 on
         * both). Any number of aliasable positions therefore crosses; what
         * remains is that every position has a name (tup_cname_buf: a struct
         * position boundary-copyable, a function position registered) and every
         * function position's signature crosses. */
        char buf[CG_CNAME_BUF_MAX];
        return tup_cname_buf(cg, rt, buf, sizeof buf) &&
               tuple_ref_positions_cross_ok(cg, rt) &&
               tuple_container_positions_cross_ok(cg, rt);
    }
    case CT_FUNC:
        return fn_sig_crosses_boundary_ok(cg, rt);
    default:
        return false; /* a handle, a conduit, a Dict of a sum, CT_OTHER */
    }
}

/* @ref fn_sig_crosses_boundary_ok (codegen_copy_internal.h). */
bool
fn_sig_crosses_boundary_ok(const cg_t *cg, const struct velo_lang_type *t)
{
    if (!fn_type_native(cg, t)) {
        return false;
    }
    int si = fn_sig_index(cg, t);
    for (int d = 0; d < g_fn_sig_cross_depth; d++) {
        if (g_fn_sig_cross_stack[d] == si) {
            return true; /* on the stack: the copy's own recursion */
        }
    }
    if (g_fn_sig_cross_depth >= FN_SIG_CROSS_DEPTH) {
        return false;
    }
    g_fn_sig_cross_stack[g_fn_sig_cross_depth++] = si;
    int mark = g_copy_walked_n; /* a true under this frame may lean on it */
    bool ok = true;
    for (int li = 0; li < cg->nlambdas && ok; li++) {
        const velo_ast_node_t *lam = cg->lambdas[li];
        if (fn_sig_index(cg, lam->rtype) != si) {
            continue; /* another signature (or a template's, unregistered) */
        }
        const velo_lang_capture_set_t *cs = cg_lambda_caps(cg, lam);
        if (cs == NULL) {
            ok = false; /* no plan entry: the gate's LAMBDA arm declines too */
            break;
        }
        for (uint32_t c = 0; c < cs->count && ok; c++) {
            ok = capture_type_crosses_boundary_ok(cg, cs->caps[c].type);
        }
    }
    g_fn_sig_cross_depth--;
    if (!ok) {
        g_copy_walked_n = mark;
    }
    return ok;
}

/* The signatures fn_sig_copy_is_share is currently asking about (the cycle
 * guard, as g_fn_sig_cross_stack is for fn_sig_crosses_boundary_ok). */
static int g_fn_sig_share_stack[FN_SIG_CROSS_DEPTH];
static int g_fn_sig_share_depth;

/* @ref fn_sig_copy_is_share (codegen_copy_internal.h). */
bool
fn_sig_copy_is_share(const cg_t *cg, const struct velo_lang_type *t)
{
    if (!fn_sig_crosses_boundary_ok(cg, t)) {
        return false;
    }
    int si = fn_sig_index(cg, t);
    for (int d = 0; d < g_fn_sig_share_depth; d++) {
        if (g_fn_sig_share_stack[d] == si) {
            return true; /* on the stack: the copy's own recursion */
        }
    }
    if (g_fn_sig_share_depth >= FN_SIG_CROSS_DEPTH) {
        return false;
    }
    g_fn_sig_share_stack[g_fn_sig_share_depth++] = si;
    bool ok = true;
    for (int li = 0; li < cg->nlambdas && ok; li++) {
        const velo_ast_node_t *lam = cg->lambdas[li];
        if (fn_sig_index(cg, lam->rtype) != si) {
            continue;
        }
        const velo_lang_capture_set_t *cs = cg_lambda_caps(cg, lam);
        if (cs == NULL) {
            ok = false;
            break;
        }
        for (uint32_t c = 0; c < cs->count && ok; c++) {
            const struct velo_lang_type *ct = tsubst_resolve(cs->caps[c].type);
            cg_ctype_t cc = ct != NULL ? ctype_of_type(ct) : CT_OTHER;
            if (cc == CT_FUNC) {
                ok = fn_sig_copy_is_share(cg, ct);
            } else {
                ok = ct_is_scalar(cc) || cc == CT_ENUM || cc == CT_STRING;
            }
        }
    }
    g_fn_sig_share_depth--;
    return ok;
}

/* True if the struct VALUE @p node (a spawn argument or an await-result
 * annotation) may cross a task boundary: it is a struct whose declaration is
 * boundary-copyable. */
bool
struct_crosses_boundary_ok(const cg_t *cg, const velo_ast_node_t *node)
{
    if (node == NULL || ctype_of(node) != CT_STRUCT || node->rtype == NULL) {
        return false;
    }
    return struct_type_crosses_boundary_ok(cg, node->rtype);
}

/* The SUM_DECL @p t names, or NULL if @p t is not a sum. A sum value is a
 * {tag, obj} velo_cgproto; the SUM_DECL's `items` are its variants (each an
 * IDENT naming an existing struct). Declared in codegen_copy_internal.h — the
 * region-slot escape gate (codegen_gate_escape.c) shares this resolver. */
const velo_ast_node_t *
sum_decl_of_type(const struct velo_lang_type *t)
{
    const struct velo_lang_type *r = tsubst_resolve(t);
    return (r != NULL && r->kind == VELO_LT_SUM) ? r->sdecl : NULL;
}

/* A SUM crosses a task boundary iff EVERY variant struct is itself
 * boundary-copyable. At the boundary the {tag, obj} value is deep-copied by
 * velo_cgproto_copy, which dispatches on the tag to the variant's
 * velo_cguser_<V>___I___copy; a variant with a non-copyable field (a
 * Socket/File, a by-ref-of-by-ref container) makes the whole sum decline —
 * mirror of struct_decl_boundary_copyable, one level up.
 *
 * Recursive: @p path is the SAME cycle-guard stack struct_decl_boundary_
 * copyable_rec threads, extended to a sum/protocol DECL NODE (JL-S1).
 * Pushing the sum itself — one frame, not one per variant — is what
 * catches a sum -> variant -> List[<same sum>] -> sum re-entry one level
 * earlier and keeps a many-variant sum from re-walking every variant per
 * re-entry. This edge (the CT_SUM/CT_PROTOCOL list-element arm of
 * container_crosses_boundary_ok_rec) must not call the PUBLIC, guardless
 * `cgproto_type_boundary_copyable`, which resets to a fresh path at depth 0:
 * an unbounded compile-time recursion on a recursive List[<sum>] shape.
 *
 * Re-entry answers copyable (JL-S3): the emitter threads the SAME src->copy map
 * across this edge that struct_is_graph_node's edges already use
 * (velo_cgproto_copy__rec / velo_cglist_proto_dup__rec — DEC-JL-2/3), so a
 * cycle through this edge terminates and shares at run time exactly as a struct
 * cycle does — the same reason a struct already on `path` is assumed copyable,
 * one level up. (See docs/json-lowering-design.md.) A re-entry that closes at a
 * STRUCT already on the path rather than at this sum itself (a variant, or
 * something further away) is a SEPARATE case this function does not need to
 * handle: struct_decl_boundary_copyable_rec's own self-check (path_contains)
 * already answers copyable for that shape too. */
static bool
sum_decl_boundary_copyable_rec(const cg_t *cg, const velo_ast_node_t *sumdecl,
                               const velo_ast_node_t **path, int depth)
{
    if (sumdecl == NULL || sumdecl->kind != VELO_AST_SUM_DECL) {
        return false;
    }
    if (path_contains(path, depth, sumdecl)) {
        /* JL-S3: cycle through this sum's own cgproto edge — map-threaded at
         * run time (velo_cgproto_copy__rec), so the cycle terminates and
         * shares. The refusal check keeps no map. */
        return !g_refuse_handles;
    }
    if (depth >= VELO_CG_MAX_STRUCT_COPY_DEPTH) {
        return false; /* pathological distinct-type nesting: box */
    }
    path[depth] = sumdecl;
    int mark = g_copy_walked_n; /* a true under this frame may lean on it */
    for (size_t i = 0; i < sumdecl->items.count; i++) {
        const velo_ast_node_t *v = sumdecl->items.items[i];
        const velo_ast_node_t *vs =
            find_struct_by_name(cg, v->mod_id, v->text, v->text_len);
        if (vs == NULL) {
            g_copy_walked_n = mark;
            return false;
        }
        /* A PARAMETERISED variant (`type X = Box[int] | Other`) is refused at
         * parse time ("a sum variant names a struct"), but a BARE reference to
         * a generic struct's name (`type X = Box | Other` naming `struct
         * Box[T]`) is not — a sum variant carries no instantiation, so there
         * is no concrete `inst` to resolve its fields under regardless. This
         * recurses with inst == NULL directly (not through
         * struct_decl_boundary_copyable_insts_rec, which needs an
         * instantiation to enumerate): a non-generic `vs` proceeds as normal,
         * and a generic `vs` hits the existing `inst == NULL` early decline
         * in struct_decl_boundary_copyable_rec — a conservative DECLINE, never
         * a wrong answer. */
        if (!struct_decl_boundary_copyable_rec(cg, vs, NULL, path, depth + 1)) {
            g_copy_walked_n = mark;
            return false;
        }
    }
    return true;
}

/* The PROTOCOL_DECL @p t denotes, or NULL if @p t is not a protocol type. Its
 * method signatures live in `->b->items` (each a bodyless TASK_DECL). */
const velo_ast_node_t *
protocol_decl_of_type(const struct velo_lang_type *t)
{
    const struct velo_lang_type *r = tsubst_resolve(t);
    return (r != NULL && r->kind == VELO_LT_PROTOCOL) ? r->sdecl : NULL;
}

/* True iff dispatching method @p name/@p len against a @p proto_ty-typed
 * (protocol) receiver lowers natively: `emit_native_dispatch_helpers` writes
 * ONE switch-on-tag function per (protocol, method) whose EVERY case arm
 * calls the satisfying struct's PLAIN method symbol unconditionally
 * (`return <struct>_<method>(...)`) — it has no fallback onto a `_run`
 * state-machine call, so this can only lower if EVERY struct in the program
 * that structurally satisfies @p proto_ty (`struct_satisfies_protocol`, the
 * checker's rule, which the boundary-copyability walk above also reads) has
 * a PLAIN symbol for this one method (`task_emits_plain_fn`) — never a
 * PARKING implementation, which emits only a `_run` machine.
 *
 * This is NOT "a parking protocol method does not dispatch natively" — that
 * shape lowers, as a sync-call-to-async through the tag switch
 * (node_is_proto_async_dispatch / lower_native_proto_dispatch_spawn), which
 * spawns each implementation's `_run` machine and never calls a plain symbol.
 * What is left is the PLAIN-CALL question, the exact protocol twin of the
 * concrete/enum arm right below this in codegen_gate.c (which asks it via
 * `callee_method_decl`, always NULL for a protocol receiver — so this predicate
 * is the only fence before the dispatch helper's unconditional plain-symbol
 * call): a NESTED protocol call, or one in any position the async root gates do
 * not admit, still has nothing but the thunk to reach, and the thunk cannot be
 * written. The EMITTER reads the same rule through protocol_decl_dispatch_ok
 * and skips exactly the thunks this refuses, so the two halves agree by
 * construction.
 *
 * MEMBERSHIP IS THE THUNK'S OWN: struct_provides_slot (name,
 * ctypes AND receiver mutability) — exactly the set of `case` arms
 * emit_native_dispatch_helpers writes, so a struct that gets no arm is
 * never asked for a plain symbol it would never be called through. A
 * name-only superset of struct_satisfies_protocol would decline MORE than
 * needed: with a parking `http.Router.handle` (it dispatches a mounted
 * resource's `ask`), EVERY protocol with a slot NAMED `handle` — `Resource`,
 * whose satisfiers are `mut self` structs Router can never stand in for —
 * would lose its plain dispatch. The thunk's arms are struct_provides_slot's
 * members, so a struct outside that set has no symbol in the thunk to be
 * missing. */
bool
protocol_dispatch_ok(const cg_t *cg, const struct velo_lang_type *proto_ty,
                     const char *name, uint32_t len)
{
    return protocol_decl_dispatch_ok(cg, protocol_decl_of_type(proto_ty), name,
                                     len);
}

/* protocol_dispatch_ok's rule, reached from the protocol DECLARATION rather
 * than from a receiver's type — the one spelling the gate (through the wrapper
 * above) and emit_native_dispatch_helpers both read, so the thunk is written
 * for exactly the (protocol, method) pairs whose plain call sites are admitted.
 * Emitting a thunk this refuses is not merely dead code: its arms name plain
 * symbols a parking implementation never emits, which is uncompilable C. */
bool
protocol_decl_dispatch_ok(const cg_t *cg, const velo_ast_node_t *proto,
                          const char *name, uint32_t len)
{
    if (proto == NULL) {
        return false; /* unreachable under the checker's contract */
    }
    const velo_ast_node_t *slot = method_of(proto, name, len);
    if (slot == NULL) {
        return false; /* unreachable under the checker's contract */
    }
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *s = cg->prog->items.items[i];
        if (s->kind != VELO_AST_STRUCT_DECL ||
            !struct_provides_slot(cg, s, slot)) {
            continue;
        }
        const velo_ast_node_t *sm = method_of(s, name, len);
        if (sm != NULL && !task_emits_plain_fn(cg, sm)) {
            return false;
        }
    }
    return true;
}

/* True if @p sdecl could sit behind a cgproto value of type @p ct (found via
 * field_cgproto_type on some OTHER struct's field) — @p ct is a SUM and
 * @p sdecl is one of its variants, or @p ct is a PROTOCOL and @p sdecl
 * structurally satisfies it (struct_satisfies_protocol — the checker's
 * rule, receiver mutability included). Read by struct_is_ref_
 * target (JL-S3): a struct with a bare/list cgproto field of type
 * @p ct makes every struct it admits a ref TARGET, needing that struct's own
 * __rec worker even when no ORDINARY struct field points to it directly —
 * this is what keeps "every struct reachable from a graph node is itself a
 * ref-target" true across a cgproto edge (struct_is_graph_node's doc). @p ct
 * may be NULL (a field with no cgproto type), which is vacuously false. */
bool
cgproto_type_admits_struct(const cg_t *cg, const struct velo_lang_type *ct,
                           const velo_ast_node_t *sdecl)
{
    if (ct == NULL) {
        return false;
    }
    const velo_ast_node_t *sumdecl = sum_decl_of_type(ct);
    if (sumdecl != NULL) {
        for (size_t i = 0; i < sumdecl->items.count; i++) {
            const velo_ast_node_t *v = sumdecl->items.items[i];
            if (find_struct_by_name(cg, v->mod_id, v->text, v->text_len) ==
                sdecl) {
                return true;
            }
        }
        return false;
    }
    const velo_ast_node_t *proto = protocol_decl_of_type(ct);
    return proto != NULL && struct_satisfies_protocol(sdecl, proto);
}

/* A PROTOCOL crosses a task boundary iff EVERY struct that could sit behind its
 * {tag, obj} velo_cgproto is boundary-copyable. Unlike a sum's fixed variant
 * list, a protocol's obj is an OPEN set — any struct that satisfies it — so we
 * conservatively require every struct in the program that structurally
 * satisfies the protocol to be copyable. At the boundary velo_cgproto_copy
 * dispatches on the tag to that struct's velo_cguser_<S>___I___copy; a
 * satisfying struct with a non-copyable field (a Socket/File, a
 * by-ref-of-by-ref container) makes the whole protocol decline. The set is the
 * CHECKER's satisfaction (struct_satisfies_protocol; a name-only superset would
 * pull in same-named impostors), exactly the structs the program can coerce
 * into the protocol, so nothing is missed — mirror of
 * sum_decl_boundary_copyable_rec, one level up.
 *
 * Recursive: mirror of sum_decl_boundary_copyable_rec's `_rec` shape (JL-S1).
 * Pushes the PROTOCOL decl node onto the shared `path`/`depth`
 * stack, then checks each satisfying struct through struct_decl_boundary_
 * copyable_insts_rec (not `_rec` directly) — unlike a sum's always-concrete
 * variant, a satisfying struct MAY be generic, and insts_rec is the one copy
 * of the per-instantiation loop, sharing this walk's stack rather than
 * resetting to a fresh one per instantiation. Re-entry at the protocol
 * itself answers copyable for the same reason the sum arm does (JL-S3,
 * DEC-JL-2/3: the map-threaded copy terminates and shares); a re-entry that
 * closes at a SATISFYING STRUCT instead is struct_decl_boundary_copyable_
 * rec's job (path_contains, already sound for that shape). */
static bool
protocol_decl_copyable_walk(const cg_t *cg, const velo_ast_node_t *proto,
                            const velo_ast_node_t **path, int depth)
{
    if (proto == NULL || proto->kind != VELO_AST_PROTOCOL_DECL) {
        return false;
    }
    if (path_contains(path, depth, proto)) {
        /* JL-S3: cycle through this protocol's own cgproto edge —
         * map-threaded at run time (velo_cgproto_copy__rec), so the cycle
         * terminates and shares. The refusal check keeps no map. */
        return !g_refuse_handles;
    }
    if (depth >= VELO_CG_MAX_STRUCT_COPY_DEPTH) {
        return false; /* pathological distinct-type nesting: box */
    }
    path[depth] = proto;
    int mark = g_copy_walked_n; /* a true under this frame may lean on it */
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *s = cg->prog->items.items[i];
        if (s->kind != VELO_AST_STRUCT_DECL) {
            continue;
        }
        if (!struct_satisfies_protocol(s, proto)) {
            continue;
        }
        bool outer_refuse = g_refuse_handles;
        g_refuse_handles = false; /* a satisfier copies as it is, or refuses */
        bool plain =
            struct_decl_boundary_copyable_insts_rec(cg, s, path, depth + 1);
        g_refuse_handles = outer_refuse;
        if (!plain && !satisfier_refusal_copyable(cg, s, path, depth + 1)) {
            g_copy_walked_n = mark;
            return false;
        }
    }
    return true;
}

static bool decl_reaches_chan(const cg_t *cg, const velo_ast_node_t *d,
                              const velo_ast_node_t **path, int depth);

/* Does a value of type @p t reach a `Chan` at any depth, a protocol through
 * every satisfier? A shape the walk cannot resolve answers true. */
static bool
type_reaches_chan(const cg_t *cg, const struct velo_lang_type *t,
                  const velo_ast_node_t **path, int depth)
{
    if (t == NULL) {
        return false;
    }
    switch (t->kind) {
    case VELO_LT_CHAN:
        return true;
    case VELO_LT_LIST:
    case VELO_LT_SET:
    case VELO_LT_OPTIONAL:
    case VELO_LT_FUTURE:
        return type_reaches_chan(cg, t->elem, path, depth);
    case VELO_LT_DICT:
        return type_reaches_chan(cg, t->key, path, depth) ||
               type_reaches_chan(cg, t->elem, path, depth);
    case VELO_LT_TUPLE:
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (type_reaches_chan(cg, t->elems[i], path, depth)) {
                return true;
            }
        }
        return false;
    case VELO_LT_ERRUNION:
        return type_reaches_chan(cg, t->elem, path, depth) ||
               decl_reaches_chan(cg, t->sdecl, path, depth);
    case VELO_LT_STRUCT:
    case VELO_LT_SUM:
    case VELO_LT_PROTOCOL:
        return decl_reaches_chan(cg, t->sdecl, path, depth);
    default:
        return false;
    }
}

/* type_reaches_chan for a struct / sum / protocol DECL @p d. A generic
 * struct answers true (its instances are not enumerated here). */
static bool
decl_reaches_chan(const cg_t *cg, const velo_ast_node_t *d,
                  const velo_ast_node_t **path, int depth)
{
    if (d == NULL || path_contains(path, depth, d)) {
        return false;
    }
    if (depth >= VELO_CG_MAX_STRUCT_COPY_DEPTH) {
        return true;
    }
    path[depth] = d;
    if (d->kind == VELO_AST_SUM_DECL) {
        for (size_t i = 0; i < d->items.count; i++) {
            const velo_ast_node_t *v = d->items.items[i];
            const velo_ast_node_t *vs =
                find_struct_by_name(cg, v->mod_id, v->text, v->text_len);
            if (vs == NULL || decl_reaches_chan(cg, vs, path, depth + 1)) {
                return true;
            }
        }
        return false;
    }
    if (d->kind == VELO_AST_PROTOCOL_DECL) {
        for (size_t i = 0; i < cg->prog->items.count; i++) {
            const velo_ast_node_t *s = cg->prog->items.items[i];
            if (s->kind == VELO_AST_STRUCT_DECL &&
                struct_satisfies_protocol(s, d) &&
                decl_reaches_chan(cg, s, path, depth + 1)) {
                return true;
            }
        }
        return false;
    }
    if (d->kind != VELO_AST_STRUCT_DECL || struct_is_extern_handle(d)) {
        return false;
    }
    if (struct_decl_is_generic(d)) {
        return true;
    }
    for (size_t i = 0; i < d->items.count; i++) {
        const velo_ast_node_t *f = d->items.items[i];
        if (f == NULL || f->kind != VELO_AST_FIELD) {
            continue;
        }
        const struct velo_lang_type *ft = field_type(d, NULL, f);
        if (g_refuse_edge_conduits && tsubst_resolve(ft) != NULL &&
            tsubst_resolve(ft)->kind == VELO_LT_CHAN) {
            continue; /* a bare Chan field: refused per value */
        }
        if (type_reaches_chan(cg, ft, path, depth + 1)) {
            return true;
        }
    }
    return false;
}

/* @ref cg_type_reaches_chan (codegen_copy_internal.h). */
bool
cg_type_reaches_chan(const cg_t *cg, const struct velo_lang_type *t)
{
    const velo_ast_node_t *path[VELO_CG_MAX_STRUCT_COPY_DEPTH];
    return type_reaches_chan(cg, tsubst_resolve(t), path, 0);
}

/* A protocol's satisfiers copy. Under a counted channel-element query a
 * protocol any satisfier of which reaches a Chan declines, walked afresh (an
 * ancestor on the path is no proof here): the VM's copy refuses a Chan behind
 * a protocol at run time (vm.c lang_value_deepcopy's dyn count), which the
 * checker cannot see. The satisfiers are then walked with share and count
 * suspended. */
static bool
protocol_decl_boundary_copyable_rec(const cg_t *cg,
                                    const velo_ast_node_t *proto,
                                    const velo_ast_node_t **path, int depth)
{
    if (!g_chan_field_counted) {
        return protocol_decl_copyable_walk(cg, proto, path, depth);
    }
    const velo_ast_node_t *fresh[VELO_CG_MAX_STRUCT_COPY_DEPTH];
    /* decl_reaches_chan skips a bare Chan field where the edge refuses it
     * per value (g_refuse_edge_conduits). */
    if (decl_reaches_chan(cg, proto, fresh, 0)) {
        return false;
    }
    bool share = cg_chan_field_share_set(false);
    bool counted = cg_chan_field_counted_set(false);
    bool ok = protocol_decl_copyable_walk(cg, proto, path, depth);
    (void)cg_chan_field_counted_set(counted);
    (void)cg_chan_field_share_set(share);
    return ok;
}

/* @ref cgproto_type_boundary_copyable, recursive: the `_rec` twin dispatching
 * to sum_decl_boundary_copyable_rec / protocol_decl_boundary_copyable_rec on
 * the SAME shared stack (JL-S1) — this is the function
 * container_crosses_boundary_ok_rec's List[<sum/protocol>] element arm calls,
 * so a List[Expr] field reached while already walking `Expr` (or one of its
 * variants) re-enters through here, keeping the ancestor path — rather than
 * through the fresh-stack public wrapper below, which would lose it. */
static bool
cgproto_type_boundary_copyable_rec(const cg_t *cg,
                                   const struct velo_lang_type *t,
                                   const velo_ast_node_t **path, int depth)
{
    if (t == NULL) {
        return false;
    }
    const struct velo_lang_type *r = tsubst_resolve(t);
    if (r == NULL) {
        return false;
    }
    if (r->kind == VELO_LT_SUM) {
        return sum_decl_boundary_copyable_rec(cg, sum_decl_of_type(r), path,
                                              depth);
    }
    if (r->kind == VELO_LT_PROTOCOL) {
        return protocol_decl_boundary_copyable_rec(cg, protocol_decl_of_type(r),
                                                   path, depth);
    }
    return false;
}

/* @ref cgproto_type_copyable_path_ok (codegen_copy_internal.h). */
bool
cgproto_type_copyable_path_ok(const cg_t *cg, const struct velo_lang_type *t,
                              const velo_ast_node_t **path, int depth)
{
    return cgproto_type_boundary_copyable_rec(cg, t, path, depth);
}

/* @ref eu_err_half_copies (codegen_copy_internal.h). */
bool
eu_err_half_copies(const cg_t *cg, const velo_ast_node_t *err)
{
    if (err->kind == VELO_AST_STRUCT_DECL) {
        return struct_decl_boundary_copyable(cg, err);
    }
    const velo_ast_node_t *path[VELO_CG_MAX_STRUCT_COPY_DEPTH];
    return sum_decl_boundary_copyable_rec(cg, err, path, 0);
}

/* A cgproto value — a {tag, obj} velo_cgproto, the shared representation of
 * BOTH a sum (CT_SUM) and a protocol (CT_PROTOCOL) — crosses a task boundary
 * iff every struct that could sit in `obj` is boundary-copyable: a sum's
 * declared variants, or every struct that satisfies the protocol. At the
 * boundary the value is deep-copied by velo_cgproto_copy (tag-dispatch to the
 * struct's velo_cguser_<S>___I___copy). */
bool
cgproto_type_boundary_copyable(const cg_t *cg, const struct velo_lang_type *t)
{
    const velo_ast_node_t *path[VELO_CG_MAX_STRUCT_COPY_DEPTH];
    return cgproto_type_boundary_copyable_rec(cg, t, path, 0);
}

/* True if @p task RETURNS a boundary-copyable sum or protocol: an awaited
 * result crosses the boundary as a {tag, obj} velo_cgproto (obj in the child's
 * freed arena) and is deep-copied into a region the child owns and hands to the
 * owner (adopted on await) via velo_cgproto_copy. */
bool
task_ret_cgproto_crosses_boundary_ok(const cg_t *cg,
                                     const velo_ast_node_t *task)
{
    return cgproto_type_boundary_copyable(cg, task_ret_type(task));
}

/* True if @p t is a boundary-copyable sum or protocol TYPE — the type-node-less
 * variant, for a select case whose future carries a cgproto element
 * (ft->elem). */
bool
cgproto_elem_type_crosses_boundary_ok(const cg_t *cg,
                                      const struct velo_lang_type *t)
{
    return cgproto_type_boundary_copyable(cg, t);
}

/* True if the program declares any struct (so the native backend threads a
 * per-run arena; a struct-free program keeps the plain no-arena shape). */
bool
program_has_structs(const cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        if (cg->prog->items.items[i]->kind == VELO_AST_STRUCT_DECL) {
            return true;
        }
    }
    return false;
}

bool
program_has_protocols(const cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        if (cg->prog->items.items[i]->kind == VELO_AST_PROTOCOL_DECL) {
            return true;
        }
    }
    return false;
}
