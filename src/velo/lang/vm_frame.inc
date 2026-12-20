/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_frame.inc -- frame locals, the slot codec at the VM's edges and the
 * operand-stack push helpers the dispatch loop inlines.
 *
 * A one-TU fragment of vm.c, included once at file scope so the dispatch loop
 * keeps inlining across it; it uses vm.c's types and earlier statics.
 */
#ifndef VELO_VM_C_FRAGMENT
#error "include only from vm.c"
#endif

/* Every call writes a whole frame (a compound literal), so its size is on
 * the call path: 56 bytes on a 64-bit target. */
_Static_assert(sizeof(void *) != 8 || sizeof(vm_frame_t) == 56,
               "vm_frame_t is on every call's path: re-measure before changing "
               "its size");

/* How many frames, from the entry's up, keep per-call long-lived structs in
 * a twin pool of their own (vm_state_t's ll_frame_structs); a deeper one
 * keeps them to the run's end. */
#define VM_LL_FRAME_STRUCT_POOLS 32

/* Free @p vm's twin pools (what a fault left in them) with the run. */
static void
vm_ll_frame_structs_free(vm_state_t *vm)
{
    for (size_t i = 0;
         vm->ll_frame_structs != NULL && i < VM_LL_FRAME_STRUCT_POOLS; i++) {
        velo_lang_struct_pool_free(&vm->ll_frame_structs[i]);
    }
    free(vm->ll_frame_structs);
    vm->ll_frame_structs = NULL;
}

/* The string pool a long-lived store of frame @p f keeps into
 * (LL_COPY, LL_CONCAT): the task's never-rewound pool for a region root's
 * chunk, the per-call pool for a chunk whose region is made per call
 * (velo_chunk_t's ll_per_call), whose first use records the frame's
 * mark there. A mark past the frame's 32-bit field keeps the frame's
 * strings in the task's never-rewound pool (ll_string_pool) instead, kept
 * to the run's end. A per-call chunk that borrows no region
 * (ll_call_borrows) keeps into the task's string pool, as the C backend
 * keeps into the call's arena: nothing rewinds that pool below the frame
 * before it returns, and an append there grows its buffer in place. */
static velo_lang_string_pool_t *
vm_frame_ll_pool(vm_state_t *vm, vm_frame_t *f)
{
    if (!f->chunk->ll_per_call) {
        return &vm->ll_string_pool;
    }
    if (!f->chunk->ll_call_borrows) {
        return &vm->string_pool;
    }
    if (!f->ll_frame) {
        if (vm->ll_frame_pool.count > UINT32_MAX) {
            return &vm->ll_string_pool;
        }
        f->ll_frame = true;
        f->ll_mark = (uint32_t)vm->ll_frame_pool.count;
    }
    return &vm->ll_frame_pool;
}

/* The string pool a long-lived op of the top frame keeps into (MM v4 slice
 * C): @p dslot1 is 0 for the frame's own region (vm_frame_ll_pool), else 1 +
 * its hidden local holding the region its call named for the store's
 * destination parameter (a frame index + 1, 0 for none). Frame k's per-call
 * region is the top of the per-call pool from its mark, so a frame above it
 * that opened its own region would adopt what joins k's: the store then
 * keeps into the never-rewound pool instead. @p *outer is set when the pool
 * is no region of the top frame's own: only a never-rewound string is then
 * long-lived enough to keep as it is. */
static velo_lang_string_pool_t *
vm_frame_ll_dest_pool(vm_state_t *vm, vm_frame_t *frames, int nframes,
                      int32_t dslot1, bool *outer)
{
    vm_frame_t *top = &frames[nframes - 1];
    *outer = false;
    int64_t v = dslot1 > 0 ? top->locals[dslot1 - 1] : 0;
    if (v <= 0 || v == nframes) {
        return vm_frame_ll_pool(vm, top);
    }
    *outer = true;
    if (v > nframes || !frames[v - 1].chunk->ll_per_call) {
        return &vm->ll_string_pool; /* a region root's (or no frame's) */
    }
    for (int64_t j = v; j < nframes; j++) {
        if (frames[j].ll_frame) {
            return &vm->ll_string_pool;
        }
    }
    return vm_frame_ll_pool(vm, &frames[v - 1]);
}

/* The struct pool an LL_MAKE_STRUCT of the top frame builds into (MM v4 T2,
 * slice C): @p dslot1 as vm_frame_ll_dest_pool's. The region's frame keeps
 * them in its own twin pool, opened here, which is no other frame's, so an
 * outer frame's region is reached directly; a region root's frame, one past
 * the twins, or a twin array the allocator refused keeps them in the
 * never-rewound pool. */
static velo_lang_struct_pool_t *
vm_frame_ll_struct_pool(vm_state_t *vm, vm_frame_t *frames, int nframes,
                        int32_t dslot1)
{
    int64_t v = dslot1 > 0 ? frames[nframes - 1].locals[dslot1 - 1] : 0;
    int64_t k = v > 0 ? v : nframes; /* the region's frame, 1-based */
    if (k > nframes || k > VM_LL_FRAME_STRUCT_POOLS ||
        !frames[k - 1].chunk->ll_per_call) {
        return &vm->ll_struct_pool;
    }
    if (vm->ll_frame_structs == NULL) {
        vm->ll_frame_structs =
            calloc(VM_LL_FRAME_STRUCT_POOLS, sizeof *vm->ll_frame_structs);
        if (vm->ll_frame_structs == NULL) {
            return &vm->ll_struct_pool;
        }
    }
    frames[k - 1].ll_sframe = true;
    return &vm->ll_frame_structs[k - 1];
}

/* A frame of @p chunk becomes frame @p k (1-based) of @p vm: an ll_per_call
 * one's twin pool fills the task pool's chunk behind as it is now, before
 * every mark the frame takes (velo_lang_struct_pool_lend); @p entry is false
 * for a frame pushed again (a generator's resume), whose marks may predate
 * it, so its twin fills none. Every push of a frame passes here (a no-op at
 * the run's entry: the twins are not allocated yet): a twin's chunk behind
 * is its CURRENT frame's. */
static inline void
vm_frame_ll_entered(vm_state_t *vm, int k, const velo_chunk_t *chunk,
                    bool entry)
{
    if (chunk->ll_per_call && vm->ll_frame_structs != NULL &&
        k <= VM_LL_FRAME_STRUCT_POOLS) {
        velo_lang_struct_pool_lend(&vm->ll_frame_structs[k - 1],
                                   entry ? &vm->struct_pool : NULL);
    }
}

/* Frame @p f leaves (its return, a CALL scope's rewind, a cancel's unwind):
 * its per-call long-lived strings join the task's string pool at its current
 * position, as old as anything else the call minted last (escape.h
 * VELO_LANG_LL_CALL). Frames nest, so the frame's strings are exactly the
 * pool's top. On OOM they stay in the per-call pool, kept until an outer
 * frame's adoption or the run's end. Its per-call structs join the task's
 * struct pool the same way, from its twin; a twin a discarded frame left is
 * adopted with the next frame that opens it, or freed with the run. */
static void
vm_frame_ll_adopt(vm_state_t *vm, vm_frame_t *f)
{
    if (f->ll_frame) {
        (void)velo_lang_string_pool_adopt(&vm->string_pool, &vm->ll_frame_pool,
                                          f->ll_mark);
        f->ll_frame = false;
    }
    if (f->ll_sframe) {
        velo_lang_struct_pool_adopt(&vm->struct_pool,
                                    &vm->ll_frame_structs[f - vm->frames]);
        f->ll_sframe = false;
    }
}

/* A frame's local-slot count as allocated: >= 1 so the block is never NULL.
 */
static size_t
frame_nlocals(const velo_chunk_t *chunk)
{
    return chunk->nlocals > 0 ? chunk->nlocals : 1;
}

/* The frame's scope-mark slot table: chunk->nscope_slots marks
 * carved out of the SAME locals-arena block, right after the locals — so they
 * are per FRAME, survive a park with the frame, and die with it at the
 * frame's locals_mark rewind (velo/lang/scope_mark.h's slot table). */
static velo_lang_scope_slots_t
frame_scope_slots(const velo_chunk_t *chunk, int64_t *locals)
{
    velo_lang_scope_slots_t t = {0};
    if (chunk->nscope_slots > 0 && locals != NULL) {
        /* Byte arithmetic from the block's start: the slots are a second
         * array in the same arena allocation (the _Static_assert below pins
         * that the alignment carries over). */
        unsigned char *block = (unsigned char *)locals;
        t.slots = (velo_lang_scope_mark_t *)(block + frame_nlocals(chunk) *
                                                         sizeof(*locals));
        t.count = chunk->nscope_slots;
    }
    return t;
}

_Static_assert(_Alignof(int64_t) >= _Alignof(velo_lang_scope_mark_t),
               "the scope slots follow the locals in one arena block");

/* THE LOCALS' STAMPS: a Debug build keeps one
 * lane byte per local slot after the frame's scope slots, in the same arena
 * block (frame_locals_alloc); NULL in Release. */
static uint8_t *
frame_lstamps(const velo_chunk_t *chunk, int64_t *locals)
{
#ifndef NDEBUG
    unsigned char *block = (unsigned char *)locals;
    return (uint8_t *)(block + frame_nlocals(chunk) * sizeof(*locals) +
                       chunk->nscope_slots * sizeof(velo_lang_scope_mark_t));
#else
    (void)chunk;
    (void)locals;
    return NULL;
#endif
}

/* THE PER-FRAME WRITTEN BITMAP (DEC-72-R4 (a)): one bit per
 * local slot, set by OP_STORE, read only by the debugger's "is this local
 * defined" answer (velo_lang_debug_local_defined) and its kind
 * (velo_lang_debug_local_kind). It answers about the SLOT, not about the
 * value in it, so it survives the 8-byte slot of S4, where "the slot is not
 * None" (the term it replaces) cannot be asked. A parameter or capture is
 * written by the caller, never by a STORE, and is in scope by its row of 0
 * instead.
 *
 * IT SITS IN FRONT OF THE LOCALS, in the same arena block (frame_locals_alloc),
 * so STORE reaches its word from `locals` alone -- no chunk read, no frame
 * field: word w of the bitmap is the w+1-th uint64_t BEFORE locals[0]. The
 * prefix is rounded to a whole number of value slots so the locals keep the
 * block's alignment. Zeroed with the frame and rewound with it. */
static size_t
frame_written_prefix(size_t nlocals)
{
    size_t words = (nlocals + 63) / 64;
    size_t bytes = words * sizeof(uint64_t);
    size_t unit = sizeof(int64_t);
    return (bytes + unit - 1) / unit * unit;
}

/* The bitmap word holding slot @p slot's bit, for a frame whose locals start at
 * @p locals (see frame_written_prefix). */
static inline uint64_t *
frame_written_word(const int64_t *locals, size_t slot)
{
    unsigned char *base = (unsigned char *)(uintptr_t)locals;
    return (uint64_t *)(base - (1 + slot / 64) * sizeof(uint64_t));
}

_Static_assert(sizeof(int64_t) % _Alignof(uint64_t) == 0,
               "the written bitmap's words stay aligned in front of the "
               "locals");

/* The bytes of a frame's locals BLOCK for @p chunk: the written bitmap
 * (frame_written_prefix), the locals (>= 1 slot so it is never NULL), the
 * scope-mark slots and, in a Debug build, the locals' stamp lane
 * (frame_lstamps). ONE size for both homes a block has: the per-task arena
 * (frame_locals_alloc, a called frame) and a generator's record (gen_mint: the
 * suspended frame lives in its instance). */
static size_t
frame_block_size(const velo_chunk_t *chunk)
{
    size_t n = frame_nlocals(chunk);
    size_t lane = 0;
#ifndef NDEBUG
    lane = n; /* the locals' stamps (frame_lstamps) */
#endif
    return frame_written_prefix(n) + n * sizeof(int64_t) +
           chunk->nscope_slots * sizeof(velo_lang_scope_mark_t) + lane;
}

/* Initialise the frame_block_size(@p chunk) bytes at @p block as a fresh
 * frame's locals: no slot written, every local zeroed (== VELO_LANG_NONE, so
 * an unwritten local reads None), each scope-mark slot UNSET (a rewind
 * before any mark is a no-op), every stamp ANY. Returns the locals pointer
 * (past the bitmap). */
static int64_t *
frame_block_init(const velo_chunk_t *chunk, unsigned char *block)
{
    size_t n = frame_nlocals(chunk);
    size_t prefix = frame_written_prefix(n);
    memset(block, 0, prefix); /* no slot written yet */
    int64_t *locals = (int64_t *)(block + prefix);
    memset(locals, 0, n * sizeof(*locals));
    velo_lang_scope_slots_t t = frame_scope_slots(chunk, locals);
    velo_lang_scope_slots_init(&t, t.slots, t.count);
#ifndef NDEBUG
    memset(frame_lstamps(chunk, locals), 0, n); /* ANY: unset */
#endif
    return locals;
}

/* Allocate a frame's locals block (frame_block_size) from the per-task
 * arena, initialised (frame_block_init). Captures the arena savepoint into
 * *out_mark; frame_return rewinds to it (LIFO). Returns NULL on allocation
 * failure. */
static int64_t *
frame_locals_alloc(vm_state_t *vm, const velo_chunk_t *chunk,
                   velo_arena_mark_t *out_mark)
{
    *out_mark = velo_arena_mark(&vm->locals_arena);
    unsigned char *block =
        velo_arena_alloc(&vm->locals_arena, frame_block_size(chunk));
    return block != NULL ? frame_block_init(chunk, block) : NULL;
}

/* ---- The slot codec at the VM's edges ------------------ */

/* The lane stamp a pushed VALUE of static kind @p k gets: the kind itself
 * for a bare kind (the codec's Debug admissibility check just admitted the
 * value's tag under it), CELL for a pair's low slot. Debug only: Release
 * has no lane (vm_state_t::stamps stays NULL there) and compiles every
 * stamp away, so the lane costs the shipping VM nothing. */
#ifndef NDEBUG
#define VM_STAMP_AT(stamps, i, k)                                              \
    do {                                                                       \
        if ((stamps) != NULL) {                                                \
            (stamps)[(i)] = (uint8_t)(k);                                      \
        }                                                                      \
    } while (0)
#else
#define VM_STAMP_AT(stamps, i, k) ((void)(stamps))
#endif

/* Push the BARE value @p v of static kind @p k at slot @p *sp of @p stack
 * (the codec's bare half, one slot) -- a native's result, a future's bare
 * payload, a container element read back as a value. A cell goes through
 * vm_push_cell. */
static inline void
vm_push_value(int64_t *stack, uint8_t *stamps, int *sp, velo_lang_type_kind_t k,
              velo_lang_value_t v)
{
    stack[*sp] = velo_lang_slot_of(k, v);
    VM_STAMP_AT(stamps, *sp, k);
    *sp += 1;
}

/* Push the CELL @p c as the inline pair (two slots). */
static inline void
vm_push_cell(int64_t *stack, uint8_t *stamps, int *sp, velo_lang_cell_t c)
{
    velo_lang_cell_store_inline(&stack[*sp], c);
    VM_STAMP_AT(stamps, *sp, VELO_VM_KIND_CELL);
    VM_STAMP_AT(stamps, *sp + 1, VELO_VM_KIND_HI);
    *sp += 2;
}

/* Push cell @p c at a site of static kind @p k, whichever its width: the
 * pair for a cell kind, the payload narrowed to @p k for a bare one. The
 * narrow is Debug-checked by @p admits: the strict slot rule, or (for a
 * task result) the operand rule. */
static inline void
vm_push_cell_checked(int64_t *stack, uint8_t *stamps, int *sp,
                     velo_lang_type_kind_t k, velo_lang_cell_t c,
                     bool (*admits)(velo_lang_type_kind_t,
                                    velo_lang_value_kind_t))
{
    if (velo_lang_slot_is_cell(k)) {
        vm_push_cell(stack, stamps, sp, c);
        return;
    }
#ifndef NDEBUG
    velo_lang_value_kind_t ctag = VELO_LANG_CELL_TAG_READ(c);
    if (!admits(k, ctag)) {
        velo_text_printf(
            stderr,
            "velo: internal error: a value of kind %d pushed from a cell "
            "tagged %d (gitea #72 S5)\n",
            (int)k, (int)ctag);
        abort();
    }
#else
    (void)admits;
#endif
    velo_lang_cell_store_as(&stack[*sp], k, c);
    VM_STAMP_AT(stamps, *sp, k);
    *sp += 1;
}

/* Push cell @p c at a site of static kind @p k (the strict rule: a None at
 * a non-struct pointer site is not a stack value -- only NARROW and an
 * unwritten local take the zero slot). */
static inline void
vm_push_cell_as(int64_t *stack, uint8_t *stamps, int *sp,
                velo_lang_type_kind_t k, velo_lang_cell_t c)
{
    vm_push_cell_checked(stack, stamps, sp, k, c, velo_lang_slot_admits);
}

/* Push a delivered cell @p c -- a task's result (an await, a select
 * capture) or a channel's element (recv, `for v in c`, an ask's reply) --
 * at static kind @p k by the operand rule: a `str | None` value rides its
 * payload's kind, so its None is the pointer kind's zero
 * (docs/optional-design.md DEC-OPT-4 (a)). The Debug check therefore
 * admits a None at any pointer kind here; the checker's types are the
 * guard. */
static inline void
vm_push_result_as(int64_t *stack, uint8_t *stamps, int *sp,
                  velo_lang_type_kind_t k, velo_lang_cell_t c)
{
    vm_push_cell_checked(stack, stamps, sp, k, c, velo_lang_slot_admits_zero);
}

/* The bare slot kind of a cell's tag (the inverse of
 * velo_lang_slot_bare_tag) -- for a value whose static kind an arm cannot
 * name (an Array element, a sum reduction: int or float by the dtype). An
 * `@extern` handle is HANDLE; a generator instance has no bare
 * kind: ANY. */
static velo_lang_type_kind_t
vm_kind_of_tag(velo_lang_value_kind_t tag)
{
    switch (tag) {
    case VELO_LANG_NONE:
        return VELO_LT_NONE;
    case VELO_LANG_INT:
        return VELO_LT_INT;
    case VELO_LANG_FLOAT:
        return VELO_LT_FLOAT;
    case VELO_LANG_BOOL:
        return VELO_LT_BOOL;
    case VELO_LANG_LIST:
        return VELO_LT_LIST;
    case VELO_LANG_FUTURE:
        return VELO_LT_FUTURE;
    case VELO_LANG_STRUCT:
        return VELO_LT_STRUCT;
    case VELO_LANG_STRING:
        return VELO_LT_STRING;
    case VELO_LANG_DICT:
        return VELO_LT_DICT;
    case VELO_LANG_SET:
        return VELO_LT_SET;
    case VELO_LANG_CHAN:
        return VELO_LT_CHAN;
    case VELO_LANG_RANGE:
        return VELO_LT_RANGE;
    case VELO_LANG_FILE:
        return VELO_LT_FILE;
    case VELO_LANG_SOCKET:
        return VELO_LT_SOCKET;
    case VELO_LANG_FUNC:
        return VELO_LT_FUNC;
    case VELO_LANG_ARRAY:
        return VELO_LT_ARRAY;
    case VELO_LANG_EXTERN:
        return VELO_LT_HANDLE;
    case VELO_LANG_GEN:
    default:
        return VELO_LT_ANY;
    }
}

/* An `@extern` call's result value @p out pushed at its result kind @p xrk:
 * always BARE (an extern returns no cell: a handle is its HANDLE slot, the
 * foreign pointer). A cell-kinded result row
 * is unreachable from a checked program -- the checker refuses a fallible
 * extern return and every extern ctype maps to a bare kind
 * (extern_ctype_slot_kind) -- and the Debug walker refuses one at compile
 * time (vm_kinds.c EXTERN_CALL), hence an assertion, not a width arm. */
static inline void
vm_push_extern_result(int64_t *stack, uint8_t *stamps, int *sp,
                      velo_lang_type_kind_t xrk, velo_lang_value_t out)
{
    assert(!velo_lang_slot_is_cell(xrk) && "an extern result is bare");
    vm_push_value(stack, stamps, sp, xrk, out);
}

/* The OK half's bare kind of a fallible native row, into @p *out (its error
 * half is the cell the CALL_NATIVE arm builds): a native's result is always
 * bare (native.h), and a cell-kinded result row is one of these. false for
 * any other row -- a new fallible row must be NAMED here, never guessed
 * (the caller faults; a Debug build aborts first). */
static bool
vm_native_ok_kind(const velo_lang_native_t *nf, velo_lang_type_kind_t *out)
{
    switch (nf->ret_kind) {
    case VELO_NAT_RET_FILE_EU:
        *out = VELO_LT_FILE;
        return true;
    case VELO_NAT_RET_SOCKET_EU:
        *out = VELO_LT_SOCKET;
        return true;
    case VELO_NAT_RET_FLOAT_EU_STR:
        *out = VELO_LT_FLOAT;
        return true;
    case VELO_NAT_RET_INT_EU_IO:
    case VELO_NAT_RET_INT_EU_STR:
        *out = VELO_LT_INT;
        return true;
    default:
        assert(false && "a cell-kinded native result row vm_native_ok_kind "
                        "does not name");
        return false;
    }
}

/* A KEYED operand (a dict key, a set element) at stack[@p at] of the keyed
 * kind @p kk: its bare value. A keyed kind is the cell-free subset; the one
 * exception is ANY, the unconstrained empty literal's (`{}`, `set()`) bottom
 * key (docs/vm-debox-design.md §R9.1), whose two-slot cell's payload the
 * int-only keyed codec would read (dict.h) -- such a dict holds no key. */
static inline velo_lang_value_t
vm_keyed_operand(const int64_t *stack, int at, velo_lang_type_kind_t kk)
{
    if (kk == VELO_LT_OPTIONAL) {
        /* a by-value `T | None` key: a view of its inline cell, borrowed
         * for the op (an insert keeps its own copy, dict.h) */
        return velo_lang_cell_view((const velo_lang_cell_t *)&stack[at]);
    }
    return velo_lang_slot_is_cell(kk)
               ? velo_lang_cell_payload(velo_lang_cell_load_inline(&stack[at]))
               : velo_lang_slot_value(stack[at], kk);
}

/* Store a popped value of static kind @p vk -- bare @p v, or the cell @p c
 * when @p vk is a cell kind -- as element @p i of @p l, whatever the list's
 * runtime stamp (a bare value under a cell stamp widens by @p vk; a cell
 * under a bare stamp narrows by the stamp). */
static void
vm_list_store(struct velo_lang_list *l, size_t i, velo_lang_type_kind_t vk,
              velo_lang_value_t v, velo_lang_cell_t c)
{
    if (velo_lang_slot_is_cell(vk)) {
        velo_lang_list_set_cell(l, i, c);
    } else if (velo_lang_slot_is_cell(velo_lang_list_slot_kind(l, i))) {
        velo_lang_list_set_cell(l, i, velo_lang_cell_of(vk, v));
    } else {
        velo_lang_list_set(l, i, v);
    }
}

/* vm_list_store's dict twin: `d[key] = <the popped value>` by the dict's
 * value kind. false on OOM or a dunder fault. */
static bool
vm_dict_store(struct velo_lang_dict *d, velo_lang_value_t key,
              velo_lang_type_kind_t vk, velo_lang_value_t v, velo_lang_cell_t c,
              const velo_cgkeyed_ops *ops)
{
    if (velo_lang_slot_is_cell(vk)) {
        return velo_lang_dict_set_cell(d, key, c, ops);
    }
    if (velo_lang_slot_is_cell(d->value_kind)) {
        return velo_lang_dict_set_cell(d, key, velo_lang_cell_of(vk, v), ops);
    }
    return velo_lang_dict_set(d, key, v, ops);
}

/* Push the value of static kind @p k whose inline representation is at
 * @p src (one slot, or a cell kind's pair) verbatim -- the stack's own
 * representation, so nothing is decoded (the generator yield latch). */
static inline void
vm_push_slots(int64_t *stack, uint8_t *stamps, int *sp, const int64_t *src,
              velo_lang_type_kind_t k)
{
    stack[*sp] = src[0];
    if (velo_lang_slot_is_cell(k)) {
        stack[*sp + 1] = src[1];
        VM_STAMP_AT(stamps, *sp, VELO_VM_KIND_CELL);
        VM_STAMP_AT(stamps, *sp + 1, VELO_VM_KIND_HI);
        *sp += 2;
        return;
    }
    VM_STAMP_AT(stamps, *sp, k);
    *sp += 1;
}

/* The slots a value of static kind @p k occupies. */
static inline int
vm_kind_slots(velo_lang_type_kind_t k)
{
    return velo_lang_slot_is_cell(k) ? 2 : 1;
}

/* The pointer a bare pointer slot holds (NULL = None). */
#define VM_SLOT_PTR(T, slot) ((T *)(uintptr_t)(slot))
/* The string OBJECT a str slot holds (its body pointer, slot.h). */
#define VM_SLOT_STR(slot)                                                      \
    velo_lang_string_of_body(VM_SLOT_PTR(velo_cgstr, (slot)))
/* The slot a string object is stored as. */
#define VM_STR_SLOT(s) ((int64_t)(uintptr_t)velo_lang_string_body(s))
#define VM_PTR_SLOT(p) ((int64_t)(uintptr_t)(p))
/* The float slot codec is the ONE union reinterpretation (cgkeyed.h), which
 * the optimiser folds away: a Release arm like ADD_FLOAT reads its operands
 * with `movsd xmm0, [stack+sp*8]` / `addsd xmm0, [stack+sp*8-8]` and stores
 * with `movsd [..], xmm0` -- no `movq`, no `cvt*`, no extra instruction at
 * all (objdump of vm.o). Keep it a union / memcpy view, never a
 * pointer cast (strict aliasing). */
#define VM_F64_SLOT(d) velo_cg_f64_to_slot(d)
#define VM_SLOT_F64(slot) velo_cg_slot_to_f64(slot)

/* Push a CONTAINER ELEMENT: the element slot @p src, stored
 * by the container's RUNTIME stamp @p rk (list.h / dict.h / set.h: a bare
 * kind its one slot by the shared codec, a cell kind a POINTER to its {tag,
 * obj} cell), at the SITE's static kind @p site (the reader's: a cell kind
 * two inline slots). Both bare: the slot is copied verbatim (the
 * container's codec IS the stack's for a bare kind) and stamped with the
 * runtime kind, which the lane admits under the site's. Otherwise the value
 * is loaded by the runtime stamp and pushed at the site's kind
 * (vm_push_cell_as): a bare element under a cell site as the inline pair, a
 * cell element under a bare site narrowed to the SITE's kind -- never by the
 * cell's tag (the tag-read push, vm_push_tagged, served only the
 * untyped macro bridge and the ANY-celled handle, both gone). Every
 * container read (INDEX, FOR_ITER, FOR_VAL, DICT_GET) goes through here, so
 * the width rule has one copy. */
static inline void
vm_push_elem(int64_t *stack, uint8_t *stamps, int *sp, int64_t src,
             velo_lang_type_kind_t rk, velo_lang_type_kind_t site)
{
    if (!velo_lang_slot_is_cell(site) && !velo_lang_slot_is_cell(rk)) {
        stack[*sp] = src;
        VM_STAMP_AT(stamps, *sp, rk);
        *sp += 1;
        return;
    }
    vm_push_cell_as(stack, stamps, sp, site, velo_lang_cell_of_slot(src, rk));
}

/* The KEY SLOT of a keyed op's key operand at stack[@p at], @p kw slots wide
 * (VELO_KEY_SLOTS): a one-slot key is its own slot; a two-slot `T | None`
 * key cell is 0 for None, else the cell's address on the operand stack,
 * borrowed for the op (velo_lang_keyed_slot's codec, dict.h). */
static inline int64_t
vm_key_slot(int64_t *stack, int at, int kw)
{
    if (kw == 1) {
        return stack[at];
    }
    const velo_lang_cell_t *c = (const velo_lang_cell_t *)&stack[at];
    return velo_lang_cell_tag_read(*c) == VELO_LANG_NONE
               ? 0
               : (int64_t)(uintptr_t)c;
}

/* Push a KEYED element (a set element, a dict key): the keyed body's slot
 * @p src under the container's static kind @p kk (dict.h's keyed codec: a
 * struct / str pointer, else the integer -- a bool its 0/1, a float its
 * bits), which is the operand stack's bare representation of that kind, so
 * the slot is copied verbatim. A keyed kind is never a cell. */
static inline void
vm_push_keyed(int64_t *stack, uint8_t *stamps, int *sp, int64_t src,
              velo_lang_type_kind_t kk)
{
    if (kk == VELO_LT_OPTIONAL) {
        /* a `T | None` key's cell slot (0 = None) as the operand stack's
         * inline cell */
        vm_push_cell(stack, stamps, sp, velo_lang_cell_load(src));
        return;
    }
    stack[*sp] = src;
    VM_STAMP_AT(stamps, *sp, kk);
    *sp += 1;
}

/* The pools a scope mark covers for @p vm: its value pools (where every
 * value is minted -- a generator frame runs on its consumer's vm_state), and
 * the future pool OP_SPAWN mints into. */
static velo_lang_scope_pools_t vm_scope_pools(vm_state_t *vm);

/* Grow a realloc'd buffer (doubling) to hold >= @p need elements of @p elem
 * bytes; mirrors the emit/add_const grow sites. Returns the (possibly moved)
 * buffer, or NULL on OOM (leaving the old buffer valid for the caller). */
static void *
vm_grow(void *buf, int *cap, int need, size_t elem)
{
    int newcap = *cap > 0 ? *cap : 16;
    while (newcap < need) {
        newcap *= 2;
    }
    void *grown = velo_memory_budget_realloc(buf, (size_t)newcap * elem);
    if (grown != NULL) {
        *cap = newcap;
    }
    return grown;
}
