/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_cow.inc -- copy-on-write across a task boundary: the owner
 * prefix, deep and shallow copies, by-reference channel elements and a
 * spawned child's result holder.
 *
 * A one-TU fragment of vm.c, included once at file scope so the dispatch loop
 * keeps inlining across it; it uses vm.c's types and earlier statics.
 */
#ifndef VELO_VM_C_FRAGMENT
#error "include only from vm.c"
#endif

/* ---- Copy-on-write across a task boundary ------------------- */

/* Every heap compound shares the velo_lang_obj_header prefix — `owner` at
 * offset 0 (object.h) — so lang_value_owner_k reads it through `v.as.obj`
 * regardless of the concrete type. Pin the invariant here (a reorder that moved
 * `owner` off offset 0 would break the prefix read below). */
_Static_assert(offsetof(struct velo_lang_list, owner) == 0, "owner not first");
_Static_assert(offsetof(struct velo_lang_struct, owner) == 0,
               "owner not first");
_Static_assert(offsetof(struct velo_lang_dict, owner) == 0, "owner not first");
_Static_assert(offsetof(struct velo_lang_set, owner) == 0, "owner not first");
_Static_assert(offsetof(struct velo_lang_string, owner) == 0,
               "owner not first");
_Static_assert(offsetof(struct velo_lang_range, owner) == 0, "owner not first");
_Static_assert(offsetof(struct velo_lang_file, owner) == 0, "owner not first");
_Static_assert(offsetof(struct velo_lang_socket, owner) == 0,
               "owner not first");
_Static_assert(offsetof(struct velo_lang_closure, owner) == 0,
               "owner not first");

/* The pool that owns @p v's compound object (its lifetime domain), or NULL for
 * a scalar / None / a shared ref-counted cell (future/chan, whose owner
 * outlives us). @p k is the value's kind derived from its STATIC type by the
 * sole caller (lang_cow_value, via cow_value_kind) — never the runtime tag.
 * Every compound carries `owner` at offset 0 (the velo_lang_obj_header prefix),
 * so once @p k says @p v is a compound the owner reads uniformly through
 * `v.as.obj` (None is the NULL object pointer, so a nullable-ref slot holding
 * None reads no owner) — no per-kind switch on the payload. */
static const void *
lang_value_owner_k(velo_lang_value_t v, velo_lang_value_kind_t k)
{
    /* An opaque @extern handle (an UNMANAGED bare foreign pointer, statically
     * a STRUCT) never gets here: the sole caller returns first on its STATIC
     * type (velo_lang_type_is_extern_handle), so a STRUCT
     * @p k always names a velo struct. */
    switch (k) {
    case VELO_LANG_LIST:
    case VELO_LANG_STRUCT:
    case VELO_LANG_DICT:
    case VELO_LANG_SET:
    case VELO_LANG_STRING:
    case VELO_LANG_RANGE:
    case VELO_LANG_FILE:
    case VELO_LANG_SOCKET:
    case VELO_LANG_FUNC:
    case VELO_LANG_ARRAY:
        /* None-safe: a statically-compound slot may hold None (a NULL object
         * pointer for a nullable struct/protocol) — that carries no owner. A
         * tag-derived @p k never hits this (None has kind NONE), but a
         * static-kind-derived one can. */
        return v.as.obj != NULL ? v.as.obj->owner : NULL;
    default:
        return NULL;
    }
}

/* Map a value's STATIC type kind to the runtime value-kind that selects its COW
 * pool (de-box Phase 5): a compound → its VELO_LANG_* kind; a scalar → NONE (no
 * owner, so COW is a no-op). Tuple is a list and protocol/sum a struct at
 * runtime. The checker guarantees a concrete sk (it rejects any/var). This
 * compound set must stay in sync with result_borrows_pool's below — a new
 * compound VELO_LT_* added to one but not the other is silently misrouted (as a
 * scalar here, as a returnable value there). */
static velo_lang_value_kind_t
cow_value_kind(velo_lang_type_kind_t sk)
{
    switch (sk) {
    case VELO_LT_LIST:
    case VELO_LT_TUPLE:
        return VELO_LANG_LIST;
    case VELO_LT_STRUCT:
    case VELO_LT_PROTOCOL:
    case VELO_LT_SUM:
        return VELO_LANG_STRUCT;
    case VELO_LT_DICT:
        return VELO_LANG_DICT;
    case VELO_LT_SET:
        return VELO_LANG_SET;
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
        /* bytes IS a pooled velo_lang_string at run time (DEC-B-1), so it
         * borrows the string pool exactly as a str does. The design's survey
         * claimed the VM's crossing copy was tag-driven and needed no arm;
         * MEASURED otherwise before this arm existed: an awaited `-> bytes`
         * child result read as a scalar here, was never re-minted into the
         * awaiter's pool, and the VM SIGSEGV'd on the print (a `select` capture
         * of one read 16 for a 3-byte value). */
        return VELO_LANG_STRING;
    case VELO_LT_RANGE:
        return VELO_LANG_RANGE;
    case VELO_LT_FILE:
        return VELO_LANG_FILE;
    case VELO_LT_SOCKET:
        return VELO_LANG_SOCKET;
    case VELO_LT_FUNC:
        return VELO_LANG_FUNC;
    case VELO_LT_ARRAY:
        /* Kept in step with result_borrows_pool above, as that function's own
         * comment requires. It is LIVE:
         * a spawned Array argument and result both reach a copy through
         * this mapping. An arm that answered "scalar" here would be a
         * silently-wrong owner. */
        return VELO_LANG_ARRAY;
    default:
        return VELO_LANG_NONE; /* scalar */
    }
}

#ifndef NDEBUG
/* DEBUG-ONLY sanity check for the VELO_OP_SPAWN Socket-move arm below:
 * after velo_lang_socket_pool_move, @p s must no
 * longer be reachable through @p pool — a linear scan is fine here, this
 * runs only under assert on a pool that is at most a handful of live
 * sockets deep. Catches a future edit that grows a SECOND copy of the move
 * (or calls it on the wrong pool) the moment it is exercised, rather than
 * leaving it to a double-close/double-free far away in time. */
static bool
vm_debug_socket_pool_contains(const velo_lang_socket_pool_t *pool,
                              const struct velo_lang_socket *s)
{
    for (size_t i = 0; i < pool->count; i++) {
        if (pool->items[i] == s) {
            return true;
        }
    }
    return false;
}

/* The File twin, for the VELO_OP_SPAWN File-move arm. */
static bool
vm_debug_file_pool_contains(const velo_lang_file_pool_t *pool,
                            const struct velo_lang_file *f)
{
    for (size_t i = 0; i < pool->count; i++) {
        if (pool->items[i] == f) {
            return true;
        }
    }
    return false;
}
#endif

/* The container VALUE tag a container op (INDEX / SET_INDEX / FOR_ITER) should
 * dispatch on, derived from the operand's baked STATIC kind @p stk (de-box D).
 * The checker guarantees a container operand, so @p stk is always one of the
 * cases below; the default is unreachable (an any/var/non-container kind never
 * reaches a container op).
 *
 * NO VELO_LT_CHAN CASE, DELIBERATELY: a channel iterates only as a `for msg in
 * ch` STATEMENT (ITER-CHAN), which compiles through its
 * own opcode (VELO_OP_CHAN_FOR_NEXT), never through FOR_ITER — a channel's
 * slot is untagged and needs the {element-kind, type-offset} pair that opcode
 * packs in its arg, which cannot coexist with FOR_ITER's own {kind, jump}
 * packing (see CHAN_FOR_NEXT's own doc). A comprehension is the other
 * FOR_ITER-family caller and the checker refuses a channel there
 * (iter_elem_type's `allow_chan` parameter), so this function's own
 * "unreachable" claim still holds. */
static velo_lang_value_kind_t
container_tag(velo_lang_type_kind_t stk)
{
    switch (stk) {
    case VELO_LT_DICT:
        return VELO_LANG_DICT;
    case VELO_LT_RANGE:
        return VELO_LANG_RANGE;
    case VELO_LT_STRING:
    case VELO_LT_BYTES: /* the same runtime object */
        return VELO_LANG_STRING;
    case VELO_LT_SET:
        return VELO_LANG_SET;
    case VELO_LT_LIST:
    case VELO_LT_TUPLE:
        return VELO_LANG_LIST;
    case VELO_LT_ARRAY:
        return VELO_LANG_ARRAY;
    case VELO_LT_FILE:
        /* ITER-FILE: `for line in f` — see
         * VELO_OP_FOR_ITER's FILE arm. */
        return VELO_LANG_FILE;
    default:
        return VELO_LANG_NONE; /* unreachable */
    }
}

/* OP_IN's dispatch: the container's STATIC kind
 * @p stk, packed into the arg by the compiler, picks the arm -- a `@flags`
 * enum is an int at run time, every container maps through container_tag.
 * The compiler refuses an unrecorded kind, so there is no
 * runtime-tag fallback: VELO_LT_ANY maps to VELO_LANG_NONE, OP_IN's
 * unreachable default arm. */
static velo_lang_value_kind_t
in_container_tag(velo_lang_type_kind_t stk)
{
    if (stk == VELO_LT_ENUM) {
        return VELO_LANG_INT;
    }
    return container_tag(stk);
}

static inline bool lang_value_is_struct(velo_lang_cell_t v);

/* Whether a task's SUCCESS @p result borrows a per-run pool and so cannot
 * escape the entry/child boundary (freed just after) — a compound: list /
 * struct / dict / set / string / range / file / socket / func. Driven by the
 * task's STATIC return-type kind @p rk (baked into the chunk at compile time,
 * de-box Phase 4), not the runtime value tag; the checker rejects an any/var
 * return, so those kinds never reach here. A None borrows nothing, so it is
 * always returnable regardless of the static kind (a nullable struct/protocol
 * return of None has
 * kind LT_STRUCT but is a scalar). Tuple is a list and protocol/sum is a struct
 * at runtime, so those map accordingly. Its compound set mirrors
 * cow_value_kind's above — keep the two in sync. @p rt is the full static
 * return type (@p rk's own, or NULL): an error union's ok half is read off
 * it. */
static bool
result_borrows_pool(velo_lang_type_kind_t rk, const velo_lang_type_t *rt,
                    velo_lang_cell_t result)
{
    /* None is the NULL object pointer (Phase 3), so an all-zero payload borrows
     * no pool — whether it is None (a nullable ref's null case) or a zero
     * scalar (returnable anyway). Read the payload bits, not the runtime tag.
     */
    if (result.as.obj == NULL) {
        return false;
    }
    switch (rk) {
    case VELO_LT_LIST:
    case VELO_LT_TUPLE:
    case VELO_LT_STRUCT:
    case VELO_LT_PROTOCOL:
    case VELO_LT_SUM: /* a variant struct at runtime */
    case VELO_LT_STRING:
    case VELO_LT_BYTES: /* a pooled string at runtime — see cow_value_kind */
    case VELO_LT_DICT:
    case VELO_LT_SET:
    case VELO_LT_RANGE:
    case VELO_LT_FILE:
    case VELO_LT_SOCKET:
    case VELO_LT_FUNC:
    case VELO_LT_ARRAY:
        /* An Array borrows the run's array pool exactly as a list borrows the
         * list pool, so a SPAWNED task's Array result is deep-copied into the
         * awaiting parent's pools here (before it, every spawned
         * Array result was refused by the checker and the live path this
         * guarded was only an embedding running some other task as the top
         * level). `main` still refuses the type
         * (main_return_cannot_escape). */
        return true; /* borrows a per-run pool */
    case VELO_LT_ERRUNION:
        /* A fallible child's result is EITHER half: the error half is a
         * struct (borrows), and the ok half borrows exactly when a plain
         * return of the union's OK type would. Decided by
         * lang_value_is_struct (the ONE struct-shaped test under
         * lang_eu_classify; it also catches a struct/sum/protocol-shaped ok
         * half, which borrows just the same, so the over-inclusion is
         * harmless HERE) and then the ok
         * half's STATIC type @p rt->elem, recursing into this same switch --
         * never the runtime tag. The recursion keeps the
         * compound set above the ONE list: it has been wrong twice as a
         * separate tag switch (review B1: File/Socket/Func; * an ARRAY ok half
         * fulfilled RAW, a SIGSEGV in the awaiting parent), each time as a
         * silent omission. A union with no recorded ok type borrows nothing
         * beyond its error struct -- defence only (every entry type-checks
         * first), where a compound ok half would cross RAW --
         * and neither does an `@extern` handle ok half (a bare foreign pointer,
         * by value -- what its EXTERN tag answered before). */
        if (lang_value_is_struct(result)) {
            return true; /* a struct (the error, or a struct-shaped ok) */
        }
        return rt != NULL && rt->elem != NULL &&
               !velo_lang_type_is_extern_handle(rt->elem) &&
               result_borrows_pool(rt->elem->kind, rt->elem, result);
    default:
        return false; /* a returnable scalar (int/float/bool/none/enum), or a
                         future/chan (rejected separately) */
    }
}

/* The name of a shared ref-counted result that cannot escape its task — a
 * future or channel (a borrowed cell whose lifetime the task does not own), or
 * NULL. Static-type driven (@p rk, baked into the chunk at compile time, de-box
 * Phase 4); the checker rejects an any/var return, so those never reach here,
 * and a None is never one of these. */
static const char *
escaping_ref_name(velo_lang_type_kind_t rk, velo_lang_value_t result)
{
    /* None (a NULL object pointer, Phase 3) is never an escaping future/chan;
     * detect it by the null payload, not the runtime tag. */
    if (result.as.obj == NULL) {
        return NULL;
    }
    switch (rk) {
    case VELO_LT_FUTURE:
        return "future";
    case VELO_LT_CHAN:
        return "channel";
    case VELO_LT_SHARED_DICT:
    case VELO_LT_SHARED_SET:
    case VELO_LT_SHARED_LIST:
    case VELO_LT_SERVED_DICT:
        return "shared collection";
    default:
        return NULL;
    }
}

/* Is @p owner one of @p vm's per-call long-lived struct twins
 * (ll_frame_structs)? A struct built there names it even after its frame's
 * adoption into the struct pool, and it is this task's own. */
static bool
vm_ll_frame_struct_owner(const vm_state_t *vm, const void *owner)
{
    uintptr_t at = (uintptr_t)owner;
    uintptr_t lo = (uintptr_t)vm->ll_frame_structs;
    return lo != 0 &&
           at - lo < VM_LL_FRAME_STRUCT_POOLS * sizeof *vm->ll_frame_structs;
}

/* This task's own pool for a value of @p kind — a value whose owner differs is
 * FOREIGN (shared across a task boundary). */
static const void *
lang_vm_owner(const vm_state_t *vm, velo_lang_value_kind_t kind)
{
    switch (kind) {
    case VELO_LANG_LIST:
        return &vm->pool;
    case VELO_LANG_STRUCT:
        return &vm->struct_pool;
    case VELO_LANG_DICT:
        return &vm->dict_pool;
    case VELO_LANG_SET:
        return &vm->set_pool;
    case VELO_LANG_STRING:
        return &vm->string_pool;
    case VELO_LANG_RANGE:
        return &vm->range_pool;
    case VELO_LANG_FILE:
        return &vm->file_pool;
    case VELO_LANG_SOCKET:
        return &vm->socket_pool;
    case VELO_LANG_FUNC:
        /* A minted function value lives in the struct arena (closure.h); a
         * capture-less one is a static record (owner NULL). */
        return &vm->struct_pool;
    case VELO_LANG_ARRAY:
        return &vm->array_pool;
    default:
        return NULL;
    }
}

/* What a deep copy met behind a protocol value, edge-free
 * (crossnote.h: the one wording both backends build). */
typedef velo_lang_cross_what_t cow_note_t;

/* Cycle / shared-substructure map for a deep-copy: original object -> its copy.
 */
typedef struct {
    const void *from;
    velo_lang_value_t to;
} cow_pair_t;
typedef struct {
    cow_pair_t *pairs;
    size_t count;
    size_t cap;
    /* When copying a RESULT out of a child (child->parent escape), a nested
     * future/chan may be CHILD-owned and would dangle when the child's pool is
     * freed — so reject it. For an ARGUMENT copy it stays false: a nested
     * conduit is parent-owned and outlives the child, so it is shared. */
    bool reject_conduit;
    /* A CHANNEL element's copy (reject_conduit set): every Chan nested in
     * the value (not behind a protocol) is shared, and the copy takes a
     * counted reference to it that this pool holds -- the envelope
     * holder's at the send (allocated at the first one), the receiving
     * task's at the recv. NULL: a result's copy, which refuses a nested
     * Chan. */
    velo_chan_pool_t **chan_dest;
    /* Set when a reject_conduit copy failed on a REFUSED member (a nested
     * conduit, File or Socket) the CHECKER sees -- the crossing table's
     * member column (crossing.c), enforced on a result and a channel element
     * -- rather than on OOM or on a member reached through
     * a PROTOCOL value (`dyn`), whose implementors the checker does not
     * enumerate (typecheck_annot_reach.c tls_reach). byref_copy's readers turn
     * it into a checker belt. */
    bool refused;
    unsigned dyn; /* protocol-typed values on the copy's current path */
    /* (DEC-741 (a)): a copy that failed on a File / Socket /
     * conduit REACHED THROUGH a protocol value (dyn > 0) -- the one refusal
     * the checker cannot make statically (the implementor set is open) --
     * records WHAT it met so the edge can say so (crossnote.h): the leaf is
     * set at the refusing leaf, each struct frame on the way out prepends
     * its field, the innermost protocol frame closes the note. */
    velo_lang_cross_walk_t walk;
} cow_map_t;

static bool
cow_map_get(const cow_map_t *m, const void *from, velo_lang_value_t *out)
{
    for (size_t i = 0; i < m->count; i++) {
        if (m->pairs[i].from == from) {
            *out = m->pairs[i].to;
            return true;
        }
    }
    return false;
}

static bool
cow_map_put(cow_map_t *m, const void *from, velo_lang_value_t to)
{
    if (m->count == m->cap) {
        size_t nc = m->cap == 0 ? 8 : m->cap * 2;
        cow_pair_t *g = realloc(m->pairs, nc * sizeof(*g));
        if (g == NULL) {
            return false;
        }
        m->pairs = g;
        m->cap = nc;
    }
    m->pairs[m->count++] = (cow_pair_t){.from = from, .to = to};
    return true;
}

/* The refusing LEAF of a copy: a File / Socket / conduit met
 * while a protocol value is on the path. Starts the note; the struct frames
 * on the way out add the field path (cow_note_unwind). A leaf met OUTSIDE a
 * protocol is the checker's own refusal and leaves no note. */
static void
cow_note_leaf(cow_map_t *m, const char *leaf)
{
    if (m->dyn > 0) {
        velo_lang_cross_leaf(&m->walk, leaf);
    }
}

/* A container frame (List / Dict / Set element) unwinding a failed copy:
 * the leaf sits in an element of this value, written "[]". */
static void
cow_note_container(cow_map_t *m)
{
    velo_lang_cross_container(&m->walk);
}

/* One struct frame unwinding a failed copy: field @p fi of @p decl is on the
 * way to the leaf. Prepends it to the path; the innermost PROTOCOL frame
 * (@p proto non-NULL, the static protocol type) closes the note as
 * "protocol P holds a LEAF at Impl.path". Frames above it add nothing. */
static void
cow_note_unwind(cow_map_t *m, const velo_ast_node_t *decl, size_t fi,
                const velo_lang_type_t *proto)
{
    const char *fname = "?";
    size_t flen = 1;
    if (decl != NULL && fi < decl->items.count) {
        fname = decl->items.items[fi]->text;
        flen = decl->items.items[fi]->text_len;
    }
    /* The names the native check bakes too (velo_ast_struct_note_name). */
    const velo_ast_node_t *pd = proto != NULL ? proto->sdecl : NULL;
    uint32_t ilen = 1;
    const char *impl =
        decl != NULL ? velo_ast_struct_note_name(decl, &ilen) : "?";
    uint32_t plen = 1;
    const char *pname = pd != NULL ? velo_ast_struct_note_name(pd, &plen) : "?";
    velo_lang_cross_unwind(&m->walk, fname, flen, impl, ilen,
                           proto != NULL ? pname : NULL, plen);
}

/* The fault line for a refused member behind a protocol (DEC-741
 * (a)): names the protocol, the member (implementor.field path) and the
 * @p edge. The checker refuses every other depth statically, so this is the
 * run-time half: a protocol's implementors are an open set. The wording is
 * crossnote.h's, shared with the native refusal. */
static void
vm_cross_refusal_msg(char *msg, size_t cap, const char *edge,
                     const cow_note_t *note)
{
    velo_lang_cross_refusal_msg(msg, cap, edge, note->what);
}

/* The six value pools a deep copy writes into, as borrowed pointers. Usually a
 * task VM's own pools (vm_pools), but a by-reference channel element is copied
 * into a STANDALONE holder that must outlive the sending task — so the copy's
 * destination is this narrow view, not a whole vm_state_t. */
typedef struct {
    velo_lang_list_pool_t *list;
    velo_lang_struct_pool_t *strct;
    velo_lang_string_pool_t *string;
    velo_lang_dict_pool_t *dict;
    velo_lang_set_pool_t *set;
    velo_lang_range_pool_t *range;
    /* SEVEN since the T3 crossing fence lifted: an Array/Tensor
     * that crosses is deep-copied like any other compound, so the destination
     * needs the pool its copy is minted in. The struct is meant to be a TOTAL
     * description of "where a deep copy writes" — an arm with no pool here
     * would have to refuse a copy for a reason that is about this struct
     * rather than about the value. */
    velo_lang_array_pool_t *array;
} value_pools_t;

/* A task VM's own pools as a deep-copy destination. */
static value_pools_t
vm_pools(vm_state_t *vm)
{
    return (value_pools_t){.list = &vm->pool,
                           .strct = &vm->struct_pool,
                           .string = &vm->string_pool,
                           .dict = &vm->dict_pool,
                           .set = &vm->set_pool,
                           .range = &vm->range_pool,
                           .array = &vm->array_pool};
}

static velo_lang_scope_pools_t
vm_scope_pools(vm_state_t *vm)
{
    return (velo_lang_scope_pools_t){.string = &vm->string_pool,
                                     .list = &vm->pool,
                                     .structs = &vm->struct_pool,
                                     .dict = &vm->dict_pool,
                                     .set = &vm->set_pool,
                                     .range = &vm->range_pool,
                                     .array = &vm->array_pool,
                                     .futures = &vm->futures};
}

/* The cell a CARRIED FUTURE's slot @p slot names (escape.h's
 * velo_lang_scope_carry_t), or NULL: the slot is a carried str / bytes
 * binding's, or holds no cell yet. */
static velo_future_t *
vm_carried_future(const velo_chunk_t *chunk, const int64_t *locals,
                  int32_t slot)
{
    if (chunk->locals[slot].slot_kind != VELO_LT_FUTURE) {
        return NULL;
    }
    return VM_SLOT_PTR(velo_future_t, locals[slot]);
}

/* The str / bytes a carried future @p cf's await copied into this task's
 * pools (result_holder_adopt caches it as the payload), or NULL: a scalar
 * result, a cell not yet consumed (its holder is outside the pools) or not
 * fulfilled. */
static const struct velo_lang_string *
vm_carried_future_str(const velo_chunk_t *chunk, int32_t slot,
                      const velo_future_t *cf)
{
    const velo_lang_type_t *ft = chunk->locals[slot].type;
    velo_lang_type_kind_t rk =
        ft != NULL && ft->elem != NULL ? ft->elem->kind : VELO_LT_ANY;
    if (rk != VELO_LT_STRING && rk != VELO_LT_BYTES) {
        return NULL;
    }
    /* the state's acquire first: a pending cell's child may still be
     * writing it */
    velo_lang_cell_t rv = velo_lang_cell_none();
    if (velo_future_get(cf, &rv, sizeof(rv)) != sizeof(rv) ||
        velo_future_owned_storage(cf) != NULL) {
        return NULL;
    }
    return rv.as.str;
}

/* Make @p cs, the copy a rewind minted again, carried future @p cf's cached
 * result, so a later await reads it and not the rewound one. */
static void
vm_carried_future_set_str(velo_future_t *cf, struct velo_lang_string *cs)
{
    velo_lang_cell_t rv = velo_lang_cell_none();
    if (velo_future_get(cf, &rv, sizeof(rv)) != sizeof(rv)) {
        return;
    }
    rv.as.str = cs;
    velo_future_replace_value(cf, &rv, sizeof(rv));
}

/* Was string @p s minted into @p pool at or after position @p mark (so a
 * rewind to it frees @p s)? A string the pool never minted (a constant, a
 * foreign one) is not. Scans the pass's own strings, newest first: the
 * rewind that follows frees exactly those. */
static bool
vm_string_minted_since(const velo_lang_string_pool_t *pool, size_t mark,
                       const struct velo_lang_string *s)
{
    for (size_t i = pool->count; i > mark && s != NULL; i--) {
        if (pool->items[i - 1] == s) {
            return true;
        }
    }
    return false;
}

/* Does @p v's active payload member hold a struct pointer, of ANY
 * declaration? The decl-less half of lang_value_struct_is below, and also
 * the one test lang_eu_classify uses — see that function's doc for why "the
 * payload is struct-shaped" is a narrower claim than "this is the error
 * half", and is nonetheless the right test at its two current callers. */
static inline bool
lang_value_is_struct(velo_lang_cell_t v)
{
    return VELO_LANG_CELL_TAG_READ(v) == VELO_LANG_STRUCT && v.as.strct != NULL;
}

/* Does @p v hold a struct value stamped with declaration @p decl? The ONE
 * low-level test behind every "is this struct-tagged value of type X" site:
 * VELO_OP_MATCH_TYPE's pattern test (general struct/sum/protocol dispatch,
 * left as the shared tag-dispatched opcode, not
 * touched here) — built on lang_value_is_struct, same as lang_eu_classify
 * below, so the decl-less half can never read the tag differently between
 * the two. */
static inline bool
lang_value_struct_is(velo_lang_cell_t v, const velo_ast_node_t *decl)
{
    return lang_value_is_struct(v) && velo_lang_struct_decl(v.as.strct) == decl;
}

/* An error-union boundary's classification of @p v
 * (docs/vm-debox-design.md DEC-72-3): mirrors the SHAPE of the C backend's
 * `velo_cgeu_X.velo__is_err` flag (an explicit is_err bool + the error
 * payload) instead of an inline "is this a struct" test duplicated at each
 * consumer — gen_pull's completion check and lang_vm_child_run/
 * lang_vm_child_finish's copy-type and result selection now all read
 * is_err/err instead of comparing .kind inline.
 *
 * NAMED HONESTLY, THIS IS "IS THE PAYLOAD STRUCT-SHAPED", NOT A TRUE is-err
 * TEST IN GENERAL: a `T ! E` value's runtime representation is still the
 * untagged payload (compiler.c's VELO_AST_FAIL/VELO_AST_RETURN comment: "the
 * error value IS the return value... the VM's tags identify it") — the VM
 * keeps no PERSISTED discriminant separate from the payload, so when the OK
 * type T is ITSELF struct/sum/protocol-shaped, an ok value also satisfies
 * `is_err == true` here. That is why the GENERAL consumers — `!`'s
 * propagation and `match`'s struct-pattern arms — do NOT use this: they go
 * through lang_value_struct_is's DECL match instead (compiler.c's TRYPROP
 * emits one VELO_OP_MATCH_TYPE per error declaration), which tells an ok
 * struct apart from an error struct by WHICH struct, not just "a struct".
 * lang_eu_classify is safe at its own two callers for two DIFFERENT reasons,
 * each argued at its call site: gen_pull's ok half is provably None (a
 * generator cannot return a value), so is_err is exact there; the child
 * copy-selection routes an ok struct/sum/protocol half through the SAME
 * struct deep-copy arm an error half would take, so misreading one as the
 * other there is harmless. Do not reuse this at a THIRD call site without
 * the same kind of argument — reach for lang_value_struct_is (with the
 * union's known error decl(s)) instead if the true is-err distinction is
 * needed. */
typedef struct {
    bool is_err;
    struct velo_lang_struct *err; /**< the struct payload found — regardless
                                    of whether it is actually the error half
                                    or a struct-shaped ok half; see the
                                    caveat above. Non-NULL iff is_err. */
} lang_eu_view_t;

static inline lang_eu_view_t
lang_eu_classify(velo_lang_cell_t v)
{
    lang_eu_view_t r = {0};
    if (lang_value_is_struct(v)) {
        r.is_err = true;
        r.err = v.as.strct;
    }
    return r;
}

/* Deep-copy @p src into the @p dest pools, cycle- and shared-substructure-safe
 * via
 * @p seen (each compound is recorded BEFORE its children, so a cycle resolves
 * to its copy). Scalars copy by value; strings re-mint; list/struct/dict/set
 * recurse. A future/chan is a ref-counted cell whose owner outlives this task,
 * so it is shared (copied by value), not duplicated. false on OOM.
 *
 * TWO ENTRY POINTS BY WIDTH: lang_value_deepcopy copies a BARE
 * value @p src whose bare kind is @p bk (its container stamp, or its static
 * slot kind); lang_cell_deepcopy copies a CELL (a sum / protocol / error union
 * / ANY value, or an untyped-layout field) and keeps its tag. Each element,
 * field and capture recurses through the entry point its OWN slot kind names.
 */
static bool lang_cell_deepcopy(value_pools_t dest, cow_map_t *seen,
                               velo_lang_cell_t src,
                               const velo_lang_type_t *type,
                               velo_lang_cell_t *out);

static bool
lang_value_deepcopy(value_pools_t dest, cow_map_t *seen, velo_lang_value_t src,
                    velo_lang_type_kind_t bk, const velo_lang_type_t *type,
                    velo_lang_value_t *out)
{
    /* An opaque @extern handle is a bare, UNMANAGED foreign pointer: its static
     * type is the extern struct (kind STRUCT), but it is NOT a
     * velo_lang_struct, so it must never flow through the struct arm below
     * (which would recurse into the foreign pointer's "fields"). Copy it by
     * value — the C library owns the pointed-to object. Told apart by @p
     * type, never a runtime tag. */
    if (velo_lang_type_is_extern_handle(type)) {
        *out = src;
        return true;
    }
    /* A `T | None` pointer payload's None is its NULL (docs/optional-design.md
     * DEC-OPT-4 (a)): nothing to copy. */
    if (type != NULL && type->nullable && src.as.obj == NULL) {
        *out = src;
        return true;
    }
    /* Dispatch on the value's STATIC type when the checker supplied it (de-box
     * D): the shape (which container) and its element/key types come from @p
     * type -- so copying a List[int] or a Dict[str, Point] reads no tag.
     * cow_value_kind maps the static kind to the value kind (tuple->list,
     * protocol/sum->struct, every scalar->none). A NULL @p type (a struct
     * field whose resolved type the object's layout cannot name, a type
     * parameter inside a tuple's position vector) dispatches on @p bk, the
     * value's own bare kind -- what its slot was stamped with. */
    velo_lang_value_kind_t vk = VELO_LANG_NONE;
    if (type == NULL) {
        /* A NULL object is None whatever the bare kind: by value, the
         * default arm (master's NONE-tag dispatch for an untyped field). */
        if (src.as.obj == NULL) {
            *out = src;
            return true;
        }
        (void)velo_lang_slot_bare_tag(bk, &vk);
    } else {
        vk = cow_value_kind(type->kind);
    }
    switch (vk) {
    case VELO_LANG_LIST: {
        if (cow_map_get(seen, src.as.list, out)) {
            return true;
        }
        /* The copy carries the source's element stamp and
         * a heterogeneous tuple's per-position kinds (S3b). */
        struct velo_lang_list *nl = velo_lang_list_new_like(
            dest.list, velo_lang_list_len(src.as.list), src.as.list);
        if (nl == NULL) {
            return false;
        }
        *out = velo_lang_list_value(nl);
        if (!cow_map_put(seen, src.as.list, *out)) {
            return false;
        }
        /* Every element is the list's element type (List[T] -> T), straight
         * from the checker — no per-item tag read. A heterogeneous tuple has
         * no uniform element: each position copies by ITS OWN static type. */
        for (size_t i = 0; i < velo_lang_list_len(src.as.list); i++) {
            const velo_lang_type_t *et = type != NULL ? type->elem : NULL;
            if (type != NULL && type->kind == VELO_LT_TUPLE &&
                type->elems != NULL && i < type->nelems) {
                et = type->elems[i];
            }
            velo_lang_type_kind_t ek = velo_lang_list_slot_kind(src.as.list, i);
            if (velo_lang_slot_is_cell(ek)) {
                velo_lang_cell_t ec;
                if (!lang_cell_deepcopy(dest, seen,
                                        velo_lang_list_get_cell(src.as.list, i),
                                        et, &ec)) {
                    cow_note_container(seen);
                    return false;
                }
                velo_lang_list_set_cell(nl, i, ec);
                continue;
            }
            velo_lang_value_t elem;
            if (!lang_value_deepcopy(dest, seen,
                                     velo_lang_list_get(src.as.list, i), ek, et,
                                     &elem)) {
                cow_note_container(seen);
                return false;
            }
            velo_lang_list_set(nl, i, elem);
        }
        return true;
    }
    case VELO_LANG_STRUCT: {
        /* None is the NULL object pointer (Phase 3): a nullable reference value
         * (static kind struct/sum/protocol) that is currently None needs no
         * deep copy — copy it by value. Detected by the NULL pointer, not the
         * tag. Only the type-directed path reaches here with a None (the tag
         * path sends a None to the default arm); e.g. a None element of a
         * List[Struct] set via `xs[i] = None`. */
        if (src.as.strct == NULL) {
            *out = src;
            return true;
        }
        if (cow_map_get(seen, src.as.strct, out)) {
            return true;
        }
        /* The copy carries the SOURCE's layout. */
        struct velo_lang_struct *ns = velo_lang_struct_new(
            dest.strct, velo_lang_struct_layout_of(src.as.strct));
        if (ns == NULL) {
            return false;
        }
        *out = velo_lang_struct_value(ns);
        if (!cow_map_put(seen, src.as.strct, *out)) {
            return false;
        }
        /* Recurse each field by its RESOLVED static type, which the object's
         * layout carries (`ftypes[i]` is the FIELD rtype with
         * the instantiation's arguments substituted once, at intern time;
         * NULL -- an untyped layout, a parameter inside a tuple's position
         * vector -- falls back to the value's own tag). The destination
         * carries the source's layout, so the copy is written by the same
         * kinds it is read by. */
        const velo_lang_struct_layout_t *layout =
            velo_lang_struct_layout_of(src.as.strct);
        if (velo_lang_struct_layout_memcpyable(layout)) {
            /* Every field a bare scalar: the slots own and
             * point at nothing, so the copy is the bytes themselves. */
            memcpy(ns->slots, src.as.strct->slots, layout->size);
            return true;
        }
        /* A value held as a PROTOCOL: its fields are the runtime
         * implementor's, which the checker's crossing walk does not
         * enumerate -- a refusal below is not a belt. */
        bool dyn = type != NULL && type->kind == VELO_LT_PROTOCOL;
        seen->dyn += dyn ? 1U : 0U;
        bool ok = true;
        size_t fi = 0;
        for (size_t i = 0; i < layout->nfields && ok; i++) {
            fi = i;
            velo_lang_type_kind_t fk = layout->kinds[i];
            if (velo_lang_slot_is_cell(fk)) {
                velo_lang_cell_t fc;
                ok = lang_cell_deepcopy(
                    dest, seen, velo_lang_struct_get_cell(src.as.strct, i),
                    layout->ftypes[i], &fc);
                if (ok) {
                    velo_lang_struct_set_cell(ns, i, fc);
                }
                continue;
            }
            velo_lang_value_t fv;
            ok = lang_value_deepcopy(dest, seen,
                                     velo_lang_struct_get(src.as.strct, i), fk,
                                     layout->ftypes[i], &fv);
            if (ok) {
                velo_lang_struct_set(ns, i, fv);
            }
        }
        seen->dyn -= dyn ? 1U : 0U;
        if (!ok) {
            cow_note_unwind(seen, layout->decl, fi, dyn ? type : NULL);
        }
        return ok;
    }
    case VELO_LANG_DICT: {
        if (cow_map_get(seen, src.as.dict, out)) {
            return true;
        }
        /* carry the out-of-line key and value types (what a slot means) */
        struct velo_lang_dict *nd = velo_lang_dict_new(
            dest.dict, src.as.dict->key_kind, src.as.dict->value_kind);
        if (nd == NULL) {
            return false;
        }
        *out = velo_lang_dict_value(nd);
        if (!cow_map_put(seen, src.as.dict, *out)) {
            return false;
        }
        /* Keys are appended with their CACHED hashes, no find (the source's
         * keys are distinct), so the copy runs no user dunder.
         * Each key/value is the dict's key/value type (Dict[K, V] -> K / V),
         * straight from the checker (type->key / type->elem) -- no per-entry
         * tag read. A NULL type (an unresolved generic struct field) still
         * threads NULL and falls back to the tag. */
        const velo_lang_type_t *kt = type != NULL ? type->key : NULL;
        const velo_lang_type_t *vt = type != NULL ? type->elem : NULL;
        const struct velo_lang_dict *sd = src.as.dict;
        bool vcell = velo_lang_slot_is_cell(sd->value_kind);
        for (size_t i = 0; i < velo_lang_dict_count(sd); i++) {
            velo_lang_value_t k;
            if (!lang_value_deepcopy(dest, seen, velo_lang_dict_key_at(sd, i),
                                     sd->key_kind, kt, &k)) {
                cow_note_container(seen);
                return false;
            }
            if (vcell) {
                velo_lang_cell_t vc;
                if (!lang_cell_deepcopy(dest, seen,
                                        velo_lang_dict_value_cell_at(sd, i), vt,
                                        &vc) ||
                    !velo_lang_dict_append_hashed_cell(
                        nd, k, vc, velo_lang_dict_hash_at(sd, i))) {
                    cow_note_container(seen);
                    return false;
                }
                continue;
            }
            velo_lang_value_t v;
            if (!lang_value_deepcopy(dest, seen, velo_lang_dict_value_at(sd, i),
                                     sd->value_kind, vt, &v) ||
                !velo_lang_dict_append_hashed(nd, k, v,
                                              velo_lang_dict_hash_at(sd, i))) {
                cow_note_container(seen);
                return false;
            }
        }
        return true;
    }
    case VELO_LANG_SET: {
        if (cow_map_get(seen, src.as.set, out)) {
            return true;
        }
        struct velo_lang_set *nse = velo_lang_set_new(dest.set);
        if (nse == NULL) {
            return false;
        }
        nse->elem_kind = src.as.set->elem_kind; /* carry the out-of-line type */
        *out = velo_lang_set_value(nse);
        if (!cow_map_put(seen, src.as.set, *out)) {
            return false;
        }
        /* Every element is the set's element type (Set[T] -> T), from the
         * checker — no per-element tag read. The copy CARRIES each entry's
         * cached hash and probes nothing: the source's members are already
         * distinct, so a crossing runs no user dunder. */
        const velo_lang_type_t *et = type != NULL ? type->elem : NULL;
        const struct velo_lang_set *ss = src.as.set;
        for (size_t i = 0; i < velo_lang_set_count(ss); i++) {
            velo_lang_value_t e;
            if (!lang_value_deepcopy(dest, seen, velo_lang_set_elem_at(ss, i),
                                     ss->elem_kind, et, &e) ||
                !velo_lang_set_append_hashed(nse, e,
                                             velo_lang_set_hash_at(ss, i))) {
                cow_note_container(seen);
                return false;
            }
        }
        return true;
    }
    case VELO_LANG_STRING: {
        if (cow_map_get(seen, src.as.str, out)) {
            return true;
        }
        struct velo_lang_string *nstr =
            velo_lang_string_new(dest.string, velo_lang_str_bytes(src.as.str),
                                 velo_lang_str_len(src.as.str));
        if (nstr == NULL) {
            return false;
        }
        *out = velo_lang_string_value(nstr);
        return cow_map_put(seen, src.as.str, *out);
    }
    case VELO_LANG_RANGE: {
        /* Immutable + acyclic: re-mint into the destination pool (no
         * recursion).
         */
        struct velo_lang_range *nr =
            velo_lang_range_new(dest.range, src.as.range->start,
                                src.as.range->stop, src.as.range->step);
        if (nr == NULL) {
            return false;
        }
        *out = velo_lang_range_value(nr);
        return true;
    }
    case VELO_LANG_ARRAY: {
        /* AN `Array[T]` / `Tensor[T, [dims]]` COPIES, unlike File/Socket/Func
         * in the refusal group below: a crossing value is rebuilt in a
         * velo_region_t, and the 64-byte-aligned block T5's kernels are
         * specified against reaches it through over-aligned allocation. (The
         * native side gets it through velo_region_arena + the arena's aligned
         * allocation, which cgarray.h's velo_cgarray_copy calls;
         * velo_region_alloc_aligned gives the region's own
         * entry point the same aligned allocation and has no production caller
         * — see region.h. This arm is the VM's half, and its pools were never
         * the obstacle.)
         *
         * THE COPY IS THE GUARANTEE, AND IT IS THE SAME MECHANISM THE REFUSAL
         * WAS. The checker's array_fence is a whitelist of POSITIONS, so it can
         * only speak about a position somebody listed — seven were missed on
         * its first writing, four wrappers and every INFERRED container type,
         * and the inferred ones heap-use-after-freed under ASan. What made the
         * property TRUE was keying on the value reaching a COPY rather than on
         * enumerating the routes to one. That is unchanged here: every route
         * to a copy now COPIES, including the wrapper nobody has thought of
         * yet, so a position the fence forgot is safe rather than dangling.
         * A VIEW is materialized by velo_lang_array_copy, which is what makes
         * the hardest case (a borrowed pointer into a borrowed pointer)
         * ordinary.
         *
         * NOT REACHED BY A PARALLEL-FOR CHILD'S SHARED BUFFER, which must stay
         * SHARED: lang_cow_value returns early for VELO_LANG_ARRAY (see its
         * own comment), and the spawn-site snapshot skips a pfor spawn by its
         * bytecode marker — so the one Array crossing that is deliberately
         * uncopied never arrives here.
         *
         * MAP-THREADED (cow_map) since two struct
         * fields -- or two list elements, a field and a capture -- aliasing
         * ONE array copy to ONE array, as every other compound does. Before,
         * the arm copied per reach (two arrays) and argued it unobservable at
         * a crossing; inside one task with `mut` it is observable
         * (`.deepcopy()`, then `c.a[0] = 1` and read `c.b[0]`). The native
         * twin threads the same map in the same commit, as this comment used
         * to demand: velo_cgarray_copy__rec (cgarray.h) from a graph-node
         * struct's __rec worker, a capture copy, and the List / Dict array
         * dups (one map per container). A view is keyed by its OWN
         * descriptor, so two views of one base stay two (materialized)
         * arrays, the identity the source had. */
        if (src.as.array == NULL) {
            *out = src;
            return true;
        }
        if (cow_map_get(seen, src.as.array, out)) {
            return true;
        }
        struct velo_lang_array *na =
            velo_lang_array_copy(dest.array, src.as.array);
        if (na == NULL) {
            return false;
        }
        *out = velo_lang_array_value(na);
        return cow_map_put(seen, src.as.array, *out);
    }
    case VELO_LANG_FUNC: {
        /* A FUNCTION VALUE (docs/function-values-design.md
         * §3.4): a record of its captures (closure.h), copied the way the
         * STRUCT arm copies a struct -- by its capture LAYOUT. A capture-less
         * value is the program's static record (owner NULL, layout NULL):
         * immortal and never written, so it is shared. A minted record is
         * re-minted in the destination struct pool by its layout and every
         * capture is copied by ITS resolved static type (`layout->ftypes[i]`,
         * the interner's capture types), through the slot codec by the
         * layout's kinds -- so a heap capture (a List, a struct) becomes the
         * copy's own, and a later parent write stays invisible to a child
         * (p17-heap). A capture that is a conduit / handle never arrives: the
         * checker refuses that lambda (lambda_capture_crosses_ok). Threaded
         * through @p seen like a struct (recorded BEFORE its captures are
         * walked): a closure capturing a struct that holds it terminates,
         * and a record reached twice copies once. */
        const struct velo_lang_closure *sc = src.as.closure;
        if (sc == NULL || sc->owner == NULL) {
            *out = src; /* None, or a static record */
            return true;
        }
        if (cow_map_get(seen, sc, out)) {
            return true;
        }
        const velo_lang_struct_layout_t *cly = sc->layout;
        struct velo_lang_closure *nc =
            velo_lang_closure_new(dest.strct, cly, sc->fn.index);
        if (nc == NULL) {
            return false;
        }
        *out = velo_lang_closure_value(nc);
        if (!cow_map_put(seen, sc, *out)) {
            return false;
        }
        if (velo_lang_struct_layout_memcpyable(cly)) {
            memcpy(nc->slots, sc->slots, cly->size);
            return true;
        }
        for (uint32_t i = 0; i < cly->nfields; i++) {
            const int64_t *at =
                (const int64_t *)((const char *)sc->slots + cly->offsets[i]);
            int64_t *to = (int64_t *)((char *)nc->slots + cly->offsets[i]);
            velo_lang_type_kind_t ck = cly->kinds[i];
            if (velo_lang_slot_is_cell(ck)) {
                velo_lang_cell_t cc;
                if (!lang_cell_deepcopy(dest, seen,
                                        velo_lang_cell_load_inline(at),
                                        cly->ftypes[i], &cc)) {
                    return false;
                }
                velo_lang_cell_store_inline(to, cc);
                continue;
            }
            velo_lang_value_t cv;
            if (!lang_value_deepcopy(dest, seen, velo_lang_slot_value(*at, ck),
                                     ck, cly->ftypes[i], &cv)) {
                return false;
            }
            *to = velo_lang_slot_of(ck, cv);
        }
        return true;
    }
    case VELO_LANG_FILE:
    case VELO_LANG_SOCKET:
        /* THE VALUES THAT CANNOT CROSS A TASK BOUNDARY BY COPY. A File /
         * Socket is SINGLE-OWNER (its fd): a spawn MOVES it (the E1 cell),
         * a result moves a Socket (lang_result_is_socket), nothing copies
         * one. Tasks rendezvous via the AF_UNIX path, not by passing a
         * handle.
         *
         * On a result / channel copy (reject_conduit) this is the E5-E7
         * member column's REFUSE, recorded as such (cow_map_t's `refused`)
         * so the crossing that READS the copy can be a checker belt (gitea
         * byref_copy's callers). A spawn ARGUMENT copy reaches here
         * too: E1's member REFUSE is the checker's, except
         * behind a protocol (the note below). */
        seen->refused = seen->reject_conduit && seen->dyn == 0 && type != NULL;
        cow_note_leaf(seen, vk == VELO_LANG_FILE ? "File" : "Socket");
        return false;
    default:
        /* The default arm is a scalar or a shared conduit cell (future/chan) --
         * cow_value_kind maps both to NONE. When the static type is threaded,
         * read the conduit-ness from it; an untyped-layout field (NULL @p
         * type) already HAS its cell's tag in vk, read once above, so the
         * test reads no second tag. */
        if (seen->reject_conduit) {
            bool is_conduit =
                type != NULL ? (type->kind == VELO_LT_FUTURE ||
                                type->kind == VELO_LT_CHAN ||
                                velo_lang_type_is_shared(type))
                             : (vk == VELO_LANG_FUTURE || vk == VELO_LANG_CHAN);
            bool is_chan = type != NULL ? type->kind == VELO_LT_CHAN
                                        : vk == VELO_LANG_CHAN;
            if (is_conduit && is_chan && seen->chan_dest != NULL &&
                seen->dyn == 0 && src.as.chan != NULL) {
                /* A Chan inside a channel element: shared, the reference
                 * counted into chan_dest. A failed adopt LEAKS the reference
                 * (the channel lives to exit), never releases it. */
                velo_chan_retain(src.as.chan);
                if (*seen->chan_dest == NULL) {
                    *seen->chan_dest = calloc(1, sizeof **seen->chan_dest);
                }
                if (*seen->chan_dest != NULL) {
                    (void)velo_chan_pool_adopt(*seen->chan_dest, src.as.chan);
                }
                *out = src;
                return true;
            }
            if (is_conduit) {
                /* the member column's REFUSE, on a checked path */
                seen->refused = seen->dyn == 0 && type != NULL;
                cow_note_leaf(seen, velo_lang_type_is_shared(type)
                                        ? "shared collection"
                                    : (type != NULL ? type->kind == VELO_LT_CHAN
                                                    : vk == VELO_LANG_CHAN)
                                        ? "Chan"
                                        : "future");
                return false; /* a child-owned conduit cannot escape in a result
                               */
            }
        }
        *out = src; /* scalar / future / chan: copy by value / share the cell */
        return true;
    }
}

/* The ONE sanctioned tag read of a copy's cell entry point (the deep copy's
 * and the shallow copy's): @p src's tag and the BARE kind it
 * names. false when the tag has no bare kind (the value is a cell kind and is
 * copied by value). */
static bool
lang_cell_bare_kind(velo_lang_cell_t src, velo_lang_value_kind_t *tag,
                    velo_lang_type_kind_t *bk)
{
    *tag = VELO_LANG_CELL_TAG_READ(src);
    *bk = vm_kind_of_tag(*tag);
    return !velo_lang_slot_is_cell(*bk);
}

/* The CELL entry point of the deep copy (see lang_value_deepcopy): @p src's
 * payload is copied by its static type @p type and the copy keeps @p src's
 * tag. An error union's one discriminant is lang_eu_classify, the cell's own:
 * a struct-shaped value (the error, or a struct-shaped ok
 * half) takes the struct arm, which reads every field's type from the
 * object's layout; any other ok value copies by the ok type, exactly as a
 * plain return would. A NULL @p type (an untyped-layout field) is copied by
 * the cell's own tag -- real data. */
static bool
lang_cell_deepcopy(value_pools_t dest, cow_map_t *seen, velo_lang_cell_t src,
                   const velo_lang_type_t *type, velo_lang_cell_t *out)
{
    if (velo_lang_type_is_extern_handle(type)) {
        *out = src;
        return true;
    }
    const velo_lang_type_t *pt = type;
    if (type != NULL && type->kind == VELO_LT_ERRUNION) {
        if (!lang_eu_classify(src).is_err) {
            return lang_cell_deepcopy(dest, seen, src, type->elem, out);
        }
        pt = NULL; /* the error struct: by its layout */
    }
    velo_lang_value_kind_t tag;
    velo_lang_type_kind_t bk;
    if (!lang_cell_bare_kind(src, &tag, &bk)) {
        /* No bare kind (a generator; an `@extern` handle is HANDLE,
         * copied by value in lang_value_deepcopy's default
         * arm): by value, the default arm's answer for that tag. */
        *out = src;
        return true;
    }
    velo_lang_value_t ov;
    if (!lang_value_deepcopy(dest, seen, velo_lang_cell_payload(src), bk, pt,
                             &ov)) {
        return false;
    }
    *out = velo_lang_cell_make(tag, ov);
    return true;
}

/* ---- `.copy()`: the SHALLOW copy (docs/mutability-design.md) --
 *
 * A NEW top-level object of the receiver's kind, minted in the CURRENT task's
 * pools (the copy lives where the task's other locals live, as a slice's
 * result does), whose members are SHARED with the original: an inner list,
 * struct or dict is the SAME object in both, and a str is shared as it is
 * across any two containers. No seen map, no recursion -- the deep arms above
 * are NOT bent into this one (a dedicated arm per kind, as the design says).
 * What it reuses: a List is the full-range SLICE (velo_lang_list_new_like +
 * velo_lang_list_copy_into, which also keeps a cell-stamped list's cells
 * private), a Dict / Set re-append each entry WITH its cached hash (the deep
 * arms' own append_hashed, so no user __hash__ / __eq__ runs), a struct copies
 * its slots by the source's own layout, an Array is velo_lang_array_copy (a
 * view is materialized; the elements are dtype scalars, so shallow = deep).
 * None (a NULL object) copies to itself, as the deep copy's does. false on
 * OOM. @p bk is the receiver's STATIC kind. */
static bool
lang_value_shallowcopy(value_pools_t dest, velo_lang_value_t src,
                       velo_lang_type_kind_t bk, velo_lang_value_t *out)
{
    switch (bk) {
    case VELO_LT_LIST: {
        if (src.as.list == NULL) {
            *out = src;
            return true;
        }
        size_t n = velo_lang_list_len(src.as.list);
        struct velo_lang_list *nl =
            velo_lang_list_new_like(dest.list, n, src.as.list);
        if (nl == NULL) {
            return false;
        }
        velo_lang_list_copy_into(nl, src.as.list, 0, (int64_t)n, 1);
        *out = velo_lang_list_value(nl);
        return true;
    }
    case VELO_LT_STRUCT: {
        if (src.as.strct == NULL) {
            *out = src;
            return true;
        }
        const velo_lang_struct_layout_t *layout =
            velo_lang_struct_layout_of(src.as.strct);
        struct velo_lang_struct *ns = velo_lang_struct_new(dest.strct, layout);
        if (ns == NULL) {
            return false;
        }
        if (velo_lang_struct_layout_memcpyable(layout)) {
            memcpy(ns->slots, src.as.strct->slots, layout->size);
        } else {
            for (size_t i = 0; i < layout->nfields; i++) {
                if (velo_lang_slot_is_cell(layout->kinds[i])) {
                    velo_lang_struct_set_cell(
                        ns, i, velo_lang_struct_get_cell(src.as.strct, i));
                } else {
                    velo_lang_struct_set(ns, i,
                                         velo_lang_struct_get(src.as.strct, i));
                }
            }
        }
        *out = velo_lang_struct_value(ns);
        return true;
    }
    case VELO_LT_DICT: {
        if (src.as.dict == NULL) {
            *out = src;
            return true;
        }
        const struct velo_lang_dict *sd = src.as.dict;
        struct velo_lang_dict *nd =
            velo_lang_dict_new(dest.dict, sd->key_kind, sd->value_kind);
        if (nd == NULL) {
            return false;
        }
        bool vcell = velo_lang_slot_is_cell(sd->value_kind);
        for (size_t i = 0; i < velo_lang_dict_count(sd); i++) {
            bool ok = vcell ? velo_lang_dict_append_hashed_cell(
                                  nd, velo_lang_dict_key_at(sd, i),
                                  velo_lang_dict_value_cell_at(sd, i),
                                  velo_lang_dict_hash_at(sd, i))
                            : velo_lang_dict_append_hashed(
                                  nd, velo_lang_dict_key_at(sd, i),
                                  velo_lang_dict_value_at(sd, i),
                                  velo_lang_dict_hash_at(sd, i));
            if (!ok) {
                return false;
            }
        }
        *out = velo_lang_dict_value(nd);
        return true;
    }
    case VELO_LT_SET: {
        if (src.as.set == NULL) {
            *out = src;
            return true;
        }
        const struct velo_lang_set *ss = src.as.set;
        struct velo_lang_set *nse = velo_lang_set_new(dest.set);
        if (nse == NULL) {
            return false;
        }
        nse->elem_kind = ss->elem_kind; /* carry the out-of-line type */
        for (size_t i = 0; i < velo_lang_set_count(ss); i++) {
            if (!velo_lang_set_append_hashed(nse, velo_lang_set_elem_at(ss, i),
                                             velo_lang_set_hash_at(ss, i))) {
                return false;
            }
        }
        *out = velo_lang_set_value(nse);
        return true;
    }
    case VELO_LT_ARRAY: {
        if (src.as.array == NULL) {
            *out = src;
            return true;
        }
        struct velo_lang_array *na =
            velo_lang_array_copy(dest.array, src.as.array);
        if (na == NULL) {
            return false;
        }
        *out = velo_lang_array_value(na);
        return true;
    }
    default:
        /* The checker admits no other kind; by value is the safe answer
         * (a scalar, a str, a handle) -- the deep copy's default arm. */
        *out = src;
        return true;
    }
}

/* The CELL entry point of the shallow copy: a sum / protocol value. The copy
 * keeps @p src's tag and shallow-copies the payload by the kind that tag
 * names -- a variant / implementor STRUCT (a new record, fields shared), or
 * None / a handle by value. */
static bool
lang_cell_shallowcopy(value_pools_t dest, velo_lang_cell_t src,
                      velo_lang_cell_t *out)
{
    velo_lang_value_kind_t tag;
    velo_lang_type_kind_t bk;
    if (!lang_cell_bare_kind(src, &tag, &bk)) {
        *out = src;
        return true;
    }
    velo_lang_value_t ov;
    if (!lang_value_shallowcopy(dest, velo_lang_cell_payload(src), bk, &ov)) {
        return false;
    }
    *out = velo_lang_cell_make(tag, ov);
    return true;
}

/* ---- by-reference channel elements ------------------------------------- *
 *
 * A str / list / set / dict / struct / sum / protocol element does not fit the
 * channel's untagged 64-bit slot, and it cannot be shared: the sender's pools
 * die with the sender, which may be long before a receiver takes the value. So
 * the SENDER deep-copies it into a standalone HOLDER — the six value pools,
 * owned by nobody else — and the slot carries a pointer to a heap ENVELOPE
 * holding {the copied value, its holder}. This is the VM's counterpart to the
 * native backend's transferable region; only the storage differs.
 *
 * Ownership transfers with the envelope, and the two free points are disjoint:
 *   - DELIVERED — the receiver copies the value into its OWN pools and frees
 *     the envelope right there (so nothing borrows the holder afterwards);
 *   - UNDELIVERED — a value sent but never received is still queued when the
 *     minting task tears its channel pool down, and velo_chan_pool_free frees
 *     it through chan_byref_slot_dtor below.
 * A delivered slot has been popped (removed from the channel's `count`), so
 * teardown never sees it: no double free. And the channel's owner outlives
 * every borrower (a nursery joins the children first), so no receiver can be
 * mid-copy when teardown runs. */
typedef struct {
    velo_lang_list_pool_t list;
    velo_lang_struct_pool_t strct;
    velo_lang_string_pool_t string;
    velo_lang_dict_pool_t dict;
    velo_lang_set_pool_t set;
    velo_lang_range_pool_t range;
    /* The seventh pool, and it is LOAD-BEARING TODAY rather than
     * reserved for a later fence move. A bare `Chan[Array[…]]` element is
     * indeed still refused by the checker — but a STRUCT with an Array FIELD
     * is not, and `Chan[W]` where `W` holds one is an ordinary by-reference
     * channel element: its deep copy reaches lang_value_deepcopy's ARRAY arm
     * with `dest.array` pointing HERE. Measured (review): a producer JOINED
     * before the parent receives, and the block is still readable afterwards
     * precisely because it lives in this holder's own pool rather than in the
     * dead sender's. chan_holder_fini therefore frees a pool that really has
     * arrays in it. */
    velo_lang_array_pool_t array;
    /* A counted reference to every Chan inside the copied value
     * (cow_map_t's chan_dest): released with the holder, so an UNDELIVERED
     * element releases what it held. NULL until the first. */
    velo_chan_pool_t *chans;
} chan_holder_t;

/* One in-flight by-reference element: the copied value (a CELL: a value
 * crossing a task boundary, DEC-72-S5-3) and what backs it. Heap-allocated
 * by the sender (chan_env_new); freed by whichever end takes ownership
 * (chan_env_free). A reader takes only @c v. Two shapes, told apart by
 * @c holder:
 *   - FULL (chan_env_full_t): @c holder points at the pools behind @c v;
 *   - FLAT (chan_env_flat_t, @c holder NULL): @c v is one all-scalar struct
 *     whose body is inline in the envelope. A message in flight then costs
 *     one malloc of its own bytes, not a holder of seven pools plus a struct
 *     chunk (tests/rss/struct_chan_inflight_1m.velo). */
typedef struct {
    velo_lang_cell_t v;
    chan_holder_t *holder;
} chan_env_t;

typedef struct {
    chan_env_t env; /* first: a chan_env_t * is this record's address */
    chan_holder_t holder;
} chan_env_full_t;

typedef struct {
    chan_env_t env; /* first, as in chan_env_full_t */
    /* The budget the body is charged to (a reference, or NULL), credited
     * back at the free, as a struct pool's chunk is. */
    velo_memory_budget_t *budget;
    /* The struct object: its header, then its slots. Its layout is the
     * program's, which outlives every queued envelope: the free reads it
     * for the credit. */
    velo_max_align_t body[];
} chan_env_flat_t;

/* Every byte of these headers is paid per message in flight: a pool (or a
 * holder) embedded in either costs a million queued structs its size again
 * (tests/rss/struct_chan_inflight_1m.velo). */
_Static_assert(sizeof(chan_env_t) <= sizeof(velo_lang_cell_t) + 8,
               "chan_env_t is the value plus one pointer");
_Static_assert(sizeof(chan_env_flat_t) <= sizeof(velo_lang_cell_t) + 16,
               "a flat envelope's header is chan_env_t plus its budget");

/* The bytes a FLAT envelope's body takes for a struct of @p layout. */
static size_t
chan_env_flat_body_bytes(const velo_lang_struct_layout_t *layout)
{
    return offsetof(struct velo_lang_struct, slots) + (size_t)layout->size;
}

/* The layout of @p src when it rides a FLAT envelope, else NULL: a non-None
 * struct (by its static type @p type and its tag; a sum or protocol static
 * type included, when the value held is such a struct) whose fields are all
 * bare scalars, the values lang_value_deepcopy's struct arm copies as one
 * memcpy and into nothing but a struct pool, and whose slots land aligned
 * right after a max-aligned object header. */
static const velo_lang_struct_layout_t *
chan_env_flat_layout(velo_lang_cell_t src, const velo_lang_type_t *type)
{
    if (type == NULL || velo_lang_type_is_extern_handle(type) ||
        cow_value_kind(type->kind) != VELO_LANG_STRUCT) {
        return NULL;
    }
    velo_lang_value_kind_t tag;
    velo_lang_type_kind_t bk;
    if (!lang_cell_bare_kind(src, &tag, &bk) || tag != VELO_LANG_STRUCT) {
        return NULL;
    }
    const struct velo_lang_struct *s = velo_lang_cell_payload(src).as.strct;
    if (s == NULL) {
        return NULL;
    }
    const velo_lang_struct_layout_t *layout = velo_lang_struct_layout_of(s);
    if (!velo_lang_struct_layout_memcpyable(layout) || layout->align == 0 ||
        layout->align > VELO_ARENA_ALIGN ||
        offsetof(struct velo_lang_struct, slots) % layout->align != 0) {
        return NULL;
    }
    return layout;
}

static value_pools_t
chan_holder_pools(chan_holder_t *h)
{
    return (value_pools_t){.list = &h->list,
                           .strct = &h->strct,
                           .string = &h->string,
                           .dict = &h->dict,
                           .set = &h->set,
                           .range = &h->range,
                           .array = &h->array};
}

static void
chan_holder_fini(chan_holder_t *h)
{
    velo_lang_list_pool_free(&h->list);
    velo_lang_struct_pool_free(&h->strct);
    velo_lang_string_pool_free(&h->string);
    velo_lang_dict_pool_free(&h->dict);
    velo_lang_set_pool_free(&h->set);
    velo_lang_array_pool_free(&h->array);
    velo_lang_range_pool_free(&h->range);
    if (h->chans != NULL) {
        velo_chan_pool_free(h->chans);
        free(h->chans);
        h->chans = NULL;
    }
}

/* Free one in-flight envelope. Also the channel's per-slot destructor (set at
 * the first by-reference send), which velo_chan_pool_free calls on every
 * UNDELIVERED slot at the minting task's teardown. */
static void
chan_env_free(chan_env_t *env)
{
    if (env->holder != NULL) {
        chan_holder_fini(env->holder);
    } else {
        chan_env_flat_t *flat = (chan_env_flat_t *)env;
        const struct velo_lang_struct *s =
            velo_lang_cell_payload(env->v).as.strct;
        velo_memory_budget_credit(
            flat->budget,
            (int64_t)chan_env_flat_body_bytes(velo_lang_struct_layout_of(s)));
        velo_memory_budget_release(flat->budget);
    }
    free(env);
}

static void
chan_byref_slot_dtor(int64_t bits)
{
    chan_env_free((chan_env_t *)(intptr_t)bits);
}

/* A received CHANNEL element: the slot's counted reference (the sender's
 * velo_chan_retain) is adopted into this run's channel pool, released when
 * the pool is freed, so the channel outlives a sender that has ended. On
 * OOM the reference is LEAKED, never released: the C backend has no fault
 * edge at its adopt (releasing there could free the channel the next
 * statement binds), and the VM leaks too so the two agree. */
static void
vm_chan_adopt(vm_state_t *root, struct velo_chan *chan)
{
    (void)velo_chan_pool_adopt(&root->chan_pool, chan);
}

/* Deep-copy @p src (whose full static type is @p type — the channel's element
 * type, baked into the send/recv instruction) into the @p dest pools. Used at
 * BOTH ends of a by-reference channel: into the envelope's holder at the send,
 * out of it into the receiver's own pools at the recv. A keyed container's
 * copy carries each entry's cached hash and runs no user dunder.
 *
 * REJECT_CONDUIT is load-bearing, not defensive. The checker bans a bare
 * `Chan`/future element because handing out the cell would give the receiver a
 * borrow with no lifetime relation to it — but a conduit NESTED IN A STRUCT
 * field walks past that check, and struct elements are exactly what this slice
 * newly admits. Without this the cell is copied by value (shared), and a child
 * that mints a channel, wraps it in a struct and sends it out leaves the
 * receiver reading a cell freed with the child's pool: a use-after-free. The
 * result path (lang_vm_child_run) sets the same flag for the same reason.
 *
 * false on OOM, or on a refused copy (a nested conduit or File/Socket), which
 * @p refused (may be NULL) then reports. */
static bool
byref_copy(value_pools_t dest, velo_lang_cell_t src,
           const velo_lang_type_t *type, velo_lang_cell_t *out, bool *refused,
           cow_note_t *note, velo_chan_pool_t **chans)
{
    cow_map_t seen = {0};
    seen.reject_conduit = true;
    seen.chan_dest = chans;
    bool ok = lang_cell_deepcopy(dest, &seen, src, type, out);
    free(seen.pairs);
    if (refused != NULL) {
        *refused = !ok && seen.refused;
    }
    if (note != NULL) {
        *note = seen.walk.note; /* a refusal behind a protocol */
    }
    return ok;
}

/* byref_copy for a CHANNEL element (a send, a recv, an ask's request): the
 * crossing happens here, every time, so a REFUSED member is a checker belt
 * (chan_elem_boundary_ok refuses a File / Socket / future at any depth in a
 * channel element, and a Chan in a request channel's request). A nested
 * Chan is counted into @p chans (NULL: refused, a request's copy). Debug
 * aborts; Release keeps the old refusal (the caller's "cannot send this
 * value on a channel" fault). */
static bool
chan_byref_copy(value_pools_t dest, velo_lang_cell_t src,
                const velo_lang_type_t *type, velo_lang_cell_t *out,
                cow_note_t *note, velo_chan_pool_t **chans)
{
    bool refused = false;
    bool ok = byref_copy(dest, src, type, out, &refused, note, chans);
    assert(!refused && "checker rule drifted: a channel element's member "
                       "crossed a REFUSE cell (typecheck_types_proto.c "
                       "chan_elem_boundary_ok)");
    return ok;
}

/* The envelope for one by-reference element @p src of static type @p type,
 * the sender's copy, into @p *out: @p note as chan_byref_copy's; a nested
 * Chan is counted into the envelope's holder when @p keep_chans, else it is
 * refused (a request's copy). VELO_SUCCESS; VELO_ERROR_OUT_OF_MEMORY when
 * the envelope cannot be allocated or a FLAT body's charge is refused (the
 * dispatch loop's exit names a refused budget); VELO_ERROR_LANG_RUNTIME when
 * the deep copy failed (a refused member, OOM inside it): the caller's
 * "cannot send this value" fault, @p note telling which. */
static velo_error_code_t
chan_env_new(velo_lang_cell_t src, const velo_lang_type_t *type,
             cow_note_t *note, bool keep_chans, chan_env_t **out)
{
    *out = NULL;
    const velo_lang_struct_layout_t *layout = chan_env_flat_layout(src, type);
    if (layout != NULL) {
        const size_t bytes = chan_env_flat_body_bytes(layout);
        chan_env_flat_t *flat = malloc(sizeof(*flat) + bytes);
        if (flat == NULL) {
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        velo_memory_budget_t *budget = velo_task_memory_budget_running();
        if (!velo_memory_budget_charge(budget, (int64_t)bytes)) {
            free(flat);
            return VELO_ERROR_OUT_OF_MEMORY;
        }
        flat->budget = velo_memory_budget_retain(budget);
        const struct velo_lang_struct *from =
            velo_lang_cell_payload(src).as.strct;
        struct velo_lang_struct *s = (struct velo_lang_struct *)flat->body;
        s->owner = flat; /* its own lifetime domain, as a holder pool is */
        s->layout = layout;
        memcpy(s->slots, from->slots, layout->size);
        velo_lang_value_kind_t tag;
        velo_lang_type_kind_t bk;
        (void)lang_cell_bare_kind(src, &tag, &bk);
        flat->env.v = velo_lang_cell_make(tag, velo_lang_struct_value(s));
        flat->env.holder = NULL;
        *out = &flat->env;
        return VELO_SUCCESS;
    }
    chan_env_full_t *full = calloc(1, sizeof(*full));
    if (full == NULL) {
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    full->env.holder = &full->holder;
    if (!chan_byref_copy(chan_holder_pools(&full->holder), src, type,
                         &full->env.v, note,
                         keep_chans ? &full->holder.chans : NULL)) {
        chan_env_free(&full->env);
        return VELO_ERROR_LANG_RUNTIME;
    }
    *out = &full->env;
    return VELO_SUCCESS;
}

/* A spawned child's by-reference RESULT in flight (DEC-SP-10
 * (a)): the child deep-copies its result into this holder's OWN pools at
 * finish, and the RESULT FUTURE owns the holder (velo_promise_fulfill_owned).
 * The parent copies the value out of it into its own pools at the FIRST
 * consumption (an `await` or a winning `select` case, result_holder_adopt),
 * which frees the holder and leaves the parent's copy as the cell's payload,
 * so a second await of the same cell reads that same copy (the aliasing
 * today's programs see). A cell nobody consumes — never awaited, a `select`
 * loser, a cancelled or faulted owner — frees the holder at its last release.
 *
 * WHY: before this, the child copied straight into the PARENT's pools the
 * moment it finished, which can be while the parent is parked inside a loop
 * iteration — an asynchronous writer above the iteration's scope mark, whose
 * value a scoped rewind would free before the later `await` read it
 * (docs/scoped-pools-design.md §3.2, the review's B4). Now nothing but the
 * parent itself ever mints into the parent's pools, and the VM's crossing is
 * the native one: settle into neutral storage, adopt at the await.
 *
 * `type` is the static type the copy is driven by (the child's return type,
 * or NULL for an error union's error half — lang_vm_child_finish's
 * classification), owned by the program, which outlives every task. */
typedef struct {
    chan_holder_t holder;
    const velo_lang_type_t *type;
    /* The child's result copy met a File / Socket / conduit behind a PROTOCOL
     * value (DEC-741 (a)): what[0] != 0. Settled like `refused`
     * (an unread result is fine), but the await / select that reads it
     * raises with this wording, not a belt: the checker cannot see it. */
    cow_note_t note;
    /* The child's result copy was REFUSED (a nested File / Socket / conduit):
     * the cell holds no value. An unread result is fine (a
     * bare or never-awaited spawn runs correctly), so the refusal is not a
     * fault at the child's finish; it is a CHECKER BELT where the value
     * would cross, the await / select adopt (result_holder_adopt), since the
     * checker refuses that await (tc_type_cross_refused). */
    bool refused;
} result_holder_t;

static void
result_holder_free(void *storage)
{
    result_holder_t *rh = storage;
    chan_holder_fini(&rh->holder);
    free(rh);
}

/* Deep-copy a result value @p src (static type @p type) into @p dest, with the
 * conduit rejection the result crossing has always used. false on OOM or a
 * refused copy, which @p refused (may be NULL) then reports. */
static bool
result_copy(value_pools_t dest, velo_lang_cell_t src,
            const velo_lang_type_t *type, velo_lang_cell_t *out, bool *refused,
            cow_note_t *note)
{
    /* Same contract as chan_byref_copy: reject_conduit fails a result that
     * nests a child-owned channel/future (it would dangle). */
    return byref_copy(dest, src, type, out, refused, note, NULL);
}

/* The consuming side of result_holder_t: @p *rv was just read out of the
 * fulfilled future @p f. If the cell still owns a holder, copy the value into
 * @p vm's pools, hand the copy back to the cell (freeing the holder) and
 * return it in @p *rv. false when the copy fails (OOM / a faulting dunder);
 * the cell keeps its holder then, and the caller raises exactly as for a
 * failed child. */
static bool
result_holder_adopt(vm_state_t *vm, velo_future_t *f, velo_lang_cell_t *rv,
                    const char *edge, char *msg, size_t msg_cap)
{
    if (velo_lang_socket_future_holds_moved(f)) {
        /* A MOVED Socket result: the cell owns a SOCKET holder
         * (velo_lang_socket_fulfill_moved, lang_vm_child_finish), not a
         * result_holder_t — take the handle into this task's own pool. The
         * same native helper the C backend's await read calls. Which holder
         * the cell owns is the discriminant, not the value's
         * runtime tag: the await/select/ask site does not carry the static
         * result type, and the holder is exactly what the move left. */
        velo_lang_socket_adopt_moved(f, &vm->socket_pool, rv, sizeof(*rv));
        return true;
    }
    if (velo_lang_file_future_holds_moved(f)) {
        velo_lang_file_adopt_moved(f, &vm->file_pool, rv, sizeof(*rv));
        return true;
    }
    result_holder_t *rh = velo_future_owned_storage(f);
    if (rh == NULL) {
        return true; /* a scalar result, or adopted by an earlier await */
    }
    if (rh->note.what[0] != '\0') {
        /* A refused member behind a PROTOCOL: not a belt, the
         * checker's walk does not enumerate implementors. Say which. */
        vm_cross_refusal_msg(msg, msg_cap, edge, &rh->note);
        return false;
    }
    if (rh->refused) {
        /* A BELT: the checker refuses awaiting / capturing a
         * result whose crossing meets a REFUSE cell (typecheck_expr.c AWAIT
         * arm, typecheck_stmt.c select CASE arm). Debug aborts; Release
         * raises as for a failed child, the old "awaited task failed". */
        assert(false && "checker rule drifted: an awaited result crossed a "
                        "REFUSE cell (tc_type_cross_refused)");
        return false;
    }
    velo_lang_cell_t copy;
    if (!result_copy(vm_pools(vm), *rv, rh->type, &copy, NULL, NULL)) {
        return false;
    }
    velo_future_adopt_owned(f, &copy, sizeof(copy));
    *rv = copy;
    return true;
}

/* Copy-on-write: if @p *v holds a FOREIGN compound (owned by another task's
 * pool, shared across a spawn boundary), deep-copy it into @p vm's pools and
 * rebind @p *v to the private copy. A no-op for an owned or scalar value.
 * Returns false on OOM (copy failed). Used both to privatise a local before a
 * mutation THROUGH it (COW_LOCAL) and a value before storing it INTO an owned
 * aggregate (COW_VALUE) — so no foreign node is ever reachable from an owned
 * root. @p type is the value's STATIC type, referenced through the chunk's
 * print_types table from the COW opcode (de-box D): its kind selects the
 * compound-vs-scalar test and the pool, and it drives the deep copy's
 * element-typed recursion — all without reading the runtime tag. A scalar type
 * is a pure no-op. NULL / an `any` residue type is treated as a scalar (no
 * copy), matching the pre-de-box behaviour. */
static bool
lang_cow_value(vm_state_t *vm, velo_lang_cell_t *v,
               const velo_lang_type_t *type, cow_note_t *note)
{
    /* An opaque @extern handle is unmanaged (a bare foreign pointer): nothing
     * to privatise, and treating it as its static struct type would dereference
     * the foreign pointer (via lang_value_owner_k / the struct deep-copy).
     * Told apart by its STATIC type, never the runtime tag. */
    if (velo_lang_type_is_extern_handle(type)) {
        return true;
    }
    assert(type != NULL && "an unrecorded COW type (gitea #753)");
    velo_lang_type_kind_t sk = type->kind;
    velo_lang_value_kind_t vk = cow_value_kind(sk);
    /* An `Array[T]` is SHARED, never privatised (parallel for): the
     * no-copy tensor builder hands a spawned child a shared reference to the
     * result buffer, and the child fills its own disjoint slot in place. A COW
     * here would deep-copy — lang_value_deepcopy's ARRAY arm does copy
     * — and that would defeat the whole point: the parent would
     * never see the child's write.
     *
     * THE ONE CORRECT ANSWER: an ordinary Array crossing is admitted, but it is
     * SNAPSHOTTED AT THE HAND-OFF (the spawn site's own
     * copy below, and the child's fulfill), exactly as a List/struct arg is,
     * so the child's local already names its private copy and there is nothing
     * foreign left for a COW to privatise. What still reaches a COW site
     * holding somebody else's block is the pfor buffer, whose whole contract
     * is that it is shared. A same-VM (owned) Array already no-ops below. */
    if (vk == VELO_LANG_ARRAY) {
        return true;
    }
    const void *owner = lang_value_owner_k(velo_lang_cell_payload(*v), vk);
    if (owner == NULL || owner == lang_vm_owner(vm, vk) ||
        (vk == VELO_LANG_STRING &&
         (owner == &vm->ll_string_pool || owner == &vm->ll_frame_pool)) ||
        (vk == VELO_LANG_STRUCT && (owner == &vm->ll_struct_pool ||
                                    vm_ll_frame_struct_owner(vm, owner)))) {
        return true; /* scalar, shared cell, or already ours */
    }
    cow_map_t seen = {0};
    velo_lang_cell_t copy;
    /* A keyed container's copy carries each entry's cached hash and runs no
     * user dunder, so it takes no keyed-ops record at all. */
    bool ok = lang_cell_deepcopy(vm_pools(vm), &seen, *v, type, &copy);
    free(seen.pairs);
    if (note != NULL) {
        *note = seen.walk.note; /* a refusal behind a protocol */
    }
    if (ok) {
        *v = copy;
    }
    return ok;
}

/* lang_cow_value over a SLOT: the value at @p at (one slot,
 * or a cell's inline pair) of static type @p type is loaded by the type's
 * kind, privatised, and stored back by it. The COW_LOCAL / COW_VALUE arms and
 * the spawn-argument snapshot read this. The copy runs on the value as a
 * cell (a bare one widened by its kind and narrowed back: an identity on the
 * slot unless the copy replaced the object). */
static bool
vm_cow_slot(vm_state_t *vm, int64_t *at, const velo_lang_type_t *type,
            cow_note_t *note)
{
    velo_lang_type_kind_t k = velo_lang_slot_kind_of_type(type);
    bool wide = velo_lang_slot_is_cell(k);
    velo_lang_cell_t v =
        wide ? velo_lang_cell_load_inline(at) : velo_lang_cell_of_slot(*at, k);
    if (!lang_cow_value(vm, &v, type, note)) {
        return false;
    }
    if (wide) {
        velo_lang_cell_store_inline(at, v);
    } else {
        *at = velo_lang_cell_narrow_slot(v, k);
    }
    return true;
}

/* `x.deepcopy()` (docs/mutability-design.md 2.3) over the value
 * at @p at (one slot, or a cell's inline pair) of static type @p type: the
 * task-crossing deep copy (lang_cell_deepcopy) into THIS task's own pools --
 * the copy lives where the task's other locals live -- under a FRESH seen map,
 * so a value reached twice inside the receiver copies once and a cycle
 * resolves to its copy (an Array too). Unlike vm_cow_slot it
 * always copies (an owned value included) and never rejects a conduit: a
 * nested Chan / future is SHARED, E1's member cell. false on
 * OOM, or on a File / Socket met behind a PROTOCOL value, which @p note then
 * names (the checker refuses every other depth). */
static bool
vm_deepcopy_slot(vm_state_t *vm, int64_t *at, const velo_lang_type_t *type,
                 cow_note_t *note)
{
    velo_lang_type_kind_t k = velo_lang_slot_kind_of_type(type);
    bool wide = velo_lang_slot_is_cell(k);
    velo_lang_cell_t v =
        wide ? velo_lang_cell_load_inline(at) : velo_lang_cell_of_slot(*at, k);
    cow_map_t seen = {0};
    velo_lang_cell_t copy;
    bool ok = lang_cell_deepcopy(vm_pools(vm), &seen, v, type, &copy);
    free(seen.pairs);
    *note = seen.walk.note;
    if (!ok) {
        return false;
    }
    if (wide) {
        velo_lang_cell_store_inline(at, copy);
    } else {
        *at = velo_lang_cell_narrow_slot(copy, k);
    }
    return true;
}

/* Take the oldest value off @p ch without parking: the one take `recv`, its
 * timed form and a select recv arm share. An envelope element is copied into
 * @p vm's pools (@p type its element type), so it lives as long as this task
 * rather than the envelope, and the envelope is freed (the delivered half of
 * the ownership split: teardown frees only what is still queued); a received
 * channel is adopted by @p root. Returns 1 with *@p out set, 0 when the
 * channel is empty, -1 when the copy failed (@p msg set). */
static int
vm_chan_take(vm_state_t *vm, vm_state_t *root, struct velo_chan *ch,
             velo_lang_type_kind_t ek, const velo_lang_type_t *type,
             velo_lang_cell_t *out, char *msg, size_t msg_cap)
{
    *out = velo_lang_cell_none();
    if (velo_lang_chan_elem_rides_envelope(ek)) {
        int64_t bits = 0;
        if (!velo_chan_try_recv_raw(ch, &bits)) {
            return 0;
        }
        chan_env_t *env = (chan_env_t *)(intptr_t)bits;
        velo_chan_pool_t *rpool = &root->chan_pool;
        bool ok =
            chan_byref_copy(vm_pools(vm), env->v, type, out, NULL, &rpool);
        chan_env_free(env);
        if (!ok) {
            snprintf(msg, msg_cap,
                     "cannot receive this value from a channel: "
                     "the copy out of the sender's storage "
                     "failed");
            return -1;
        }
        return 1;
    }
    velo_lang_value_t pv = velo_lang_none();
    if (!velo_lang_chan_try_recv(ch, &pv, ek)) {
        return 0;
    }
    if (ek == VELO_LT_CHAN) {
        vm_chan_adopt(root, pv.as.chan);
    }
    *out = velo_lang_cell_of(ek, pv);
    return 1;
}
