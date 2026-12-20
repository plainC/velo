/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file compiler_locals.c
 * @brief VM compiler: the local-slot table and the load / store emitters.
 *
 * Slot lookup, allocation and definition (the table lives in the chunk, so a
 * debugger reads the same array), the typed load, store, pop and dup
 * emitters, and jump patching.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/bytecode.h"
#include "velo/lang/compiler_internal.h"
#include "velo/lang/slot.h" /* velo_lang_slot_kind_of_type (container stamps), _bare_tag */
#include "velo/lang/type.h"
#include "velo/lang/vm_kinds.h"

int
local_get(const compiler_t *co, const char *name, uint32_t len)
{
    /* An EMPTY name never resolves: a compiler temporary is recorded with
     * len 0, and `memcmp(_, _, 0) == 0` would otherwise hand a caller asking
     * for "" the first anonymous slot. No caller passes one today; refusing it
     * here is what keeps that true as the table grows a second reader. */
    if (len == 0) {
        return -1;
    }
    /* The NEWEST row of the name: a name
     * rebound at a kind its row does not admit gets a fresh row
     * (local_define), and the checker's retyping is source-ordered, so the
     * last row defined is the one a later binding means. A USE resolves
     * through local_get_kind, which also honours the checker's flow merge. */
    for (size_t i = co->chunk->nlocals; i > co->local_floor; i--) {
        if (co->chunk->locals[i - 1].len == len &&
            memcmp(co->chunk->locals[i - 1].name, name, len) == 0) {
            return (int)(i - 1);
        }
    }
    return -1;
}

/* The newest row of @p name whose slot kind is the same class as @p kind
 * (each admits the other: velo_lang_vm_kind_admits both ways), or -1. THE
 * ONE ROW RULE a binding and a use share: local_get_kind reads
 * through it and local_define_kind writes through it, so a name has at most
 * one row per class -- a retype that RESTORES an earlier kind (`v = 4`,
 * `v = "s"`, `v = 3`) writes the int row it already has rather than minting
 * a second one. Two rows of one class are the defect: a use resolves by its
 * stamped kind to the newest of them, which on a path that skipped the
 * newer binding (an `if` arm, a `continue` / `break`, the loop's back edge)
 * was never written there. A CELL row is no exception: it
 * takes only a cell binding, so `v = 4`, `v = mk_shape()`, `v = 5` writes
 * the int row again rather than widening the 5 into the sum's row the int
 * read never looks at. Native's cg_alloc_bind also reuses an older
 * allocation, not only the newest one; the VM matches by slot-kind class,
 * coarser than native's C-type identity. */
static int
local_get_class(const compiler_t *co, const char *name, uint32_t len,
                velo_vm_kind_t kind)
{
    if (len == 0) {
        return -1;
    }
    for (size_t i = co->chunk->nlocals; i > co->local_floor; i--) {
        const velo_local_entry_t *row = &co->chunk->locals[i - 1];
        if (row->len == len && memcmp(row->name, name, len) == 0 &&
            velo_lang_vm_kind_admits(row->slot_kind, kind) &&
            velo_lang_vm_kind_admits(kind, row->slot_kind)) {
            return (int)(i - 1);
        }
    }
    return -1;
}

/* The row a USE of @p name recorded at slot kind @p kind reads:
 * the newest row of the name whose kind IS that kind -- the checker's
 * flow merge decides which binding a read past a match sees (a capture that
 * shadowed a parameter in an arm that diverges leaves the parameter's row
 * live; the capture of a total single arm is the live one) --
 * else the newest row of the name (a narrowed read of a cell row, which
 * emit_load_as unwraps). -1 when the name has no row. */
int
local_get_kind(const compiler_t *co, const char *name, uint32_t len,
               velo_vm_kind_t kind)
{
    int row = local_get_class(co, name, len, kind);
    return row >= 0 ? row : local_get(co, name, len);
}

size_t
co_default_scope_enter(compiler_t *co, uint16_t mod)
{
    size_t saved = co->local_floor;
    co->local_floor = co->chunk->nlocals;
    co->cur_mod = mod;
    return saved;
}

void
co_default_scope_leave(compiler_t *co, size_t saved_floor, uint16_t saved_mod)
{
    assert(saved_floor <= co->local_floor);
    co->local_floor = saved_floor;
    co->cur_mod = saved_mod;
}

/* Whether slot kind @p k is a two-slot CELL on the operand stack and in a
 * local row (DEC-72-R2 (b)): the slot codec's own predicate
 * over the type kinds; the VM-only codes (a generator handle, MIXED, HI)
 * are one slot. THE one copy of the width rule in this file. */
bool
kind_is_cell(velo_vm_kind_t k)
{
    return k < VELO_LT_KIND_COUNT &&
           velo_lang_slot_is_cell((velo_lang_type_kind_t)k);
}

/* The slot kind of static type @p t, resolved through the active generic
 * bindings. */
velo_vm_kind_t
type_slot_kind(const velo_lang_type_t *t)
{
    return (velo_vm_kind_t)velo_lang_slot_kind_of_type(cc_resolve_tvar(t));
}

/* The local slot of the ROOT variable of a mutation target — walk the ATTR /
 * INDEX base chain to an IDENT — or -1 if the root is not a simple local. A
 * mutation through such a local emits VELO_OP_COW_LOCAL first, so a foreign
 * (shared-across-a-boundary) compound is copy-on-written before it is mutated;
 * copying the whole graph at the root makes every reachable node owned. When a
 * slot is found, @p *out_root (if non-NULL) is set to the root IDENT node, so
 * the caller can bake ITS static kind — the local's own type, not the
 * sub-expression's (e.g. `xs[i].f = v` roots at the LIST `xs`, not the struct
 * `xs[i]`) — into the COW opcode. */
int
cow_root_slot(const compiler_t *co, const velo_ast_node_t *base,
              const velo_ast_node_t **out_root)
{
    while (base != NULL &&
           (base->kind == VELO_AST_ATTR || base->kind == VELO_AST_INDEX)) {
        base = base->a;
    }
    if (base != NULL && base->kind == VELO_AST_IDENT) {
        if (out_root != NULL) {
            *out_root = base;
        }
        return local_get_kind(co, base->text, base->text_len,
                              node_slot_kind(base));
    }
    return -1;
}

/* Append a fresh local slot bound to (name,len) with static type @p type
 * (NULL = unknown; see velo_local_entry_t) and slot kind @p kind; returns
 * the slot (-1 on OOM). A CELL kind appends the row's HI twin right after
 * it: the pair's second slot, a nameless row of kind
 * VELO_VM_KIND_HI, so `nlocals` counts SLOTS and a row's index is its first.
 * Does not dedupe — callers wanting reuse go through local_define. */
static int
local_append_kind(compiler_t *co, const char *name, uint32_t len,
                  const velo_lang_type_t *type, velo_vm_kind_t kind)
{
    velo_chunk_t *ch = co->chunk;
    if (ch->nlocals + 2 > ch->locals_cap) {
        size_t newcap = ch->locals_cap == 0 ? 8 : ch->locals_cap * 2;
        velo_local_entry_t *grown =
            realloc(ch->locals, newcap * sizeof(*grown));
        if (grown == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return -1;
        }
        ch->locals = grown;
        ch->locals_cap = newcap;
    }
    /* The ONLY write to nlocals is the increment below, on a chunk that is
     * zero-initialised per function — it is never popped, rewound or reset. So
     * it ascends from 0 and cannot index before the buffer. That is what makes
     * the row a faithful debug record and not an approximation
     * (velo_local_entry_t). */
    assert(ch->nlocals + 1 < ch->locals_cap);
    assert(len == 0 || ch->count > 0 || !co->prologue_done);
    ch->locals[ch->nlocals] = (velo_local_entry_t){
        .name = name,
        .len = len,
        /* `count` is the index the next emit will occupy — the compiler's one
         * spelling of "here" (patch_jump and record_position both use it). */
        .first_defined_at = (uint32_t)ch->count,
        /* Resolved through the active generic bindings, as every other
         * type-reading site in the compiler does, so a specialized body's `T`
         * reaches the table concrete rather than printing as `T`. INERT TODAY
         * and measured so: front-end monomorphization substitutes each clone's
         * nodes before the compiler sees them, so no local has ever received a
         * raw VAR on the corpus. A belt, kept so this stays true if that
         * changes. */
        .type = cc_resolve_tvar(type),
        /* The SLOT kind: the type's slot-codec stamp, a cell
         * (ANY) for an untyped row -- or the VM-only kind the caller named
         * for the two rows no type names (velo_local_entry_t's doc). */
        .slot_kind = kind,
    };
    int slot = (int)ch->nlocals++;
    if (kind_is_cell(kind)) {
        ch->locals[ch->nlocals] = (velo_local_entry_t){
            .name = "",
            .len = 0,
            .first_defined_at = (uint32_t)ch->count,
            .type = NULL,
            .slot_kind = VELO_VM_KIND_HI,
        };
        ch->nlocals++;
    }
    return slot;
}

/* local_append_kind with the slot kind the type names. */
int
local_append(compiler_t *co, const char *name, uint32_t len,
             const velo_lang_type_t *type)
{
    return local_append_kind(co, name, len, type, type_slot_kind(type));
}

/* A compiler-generated temporary: an anonymous slot (no source name, so
 * nothing for a debugger to show) of static type @p type -- the type of the
 * value the emitter is about to STORE in it, which the kind walker checks
 * that STORE and every LOAD against. Distinct from
 * local_append so that every NAMED binding is forced to say what type it
 * has; a temporary holding what no type names (a generator handle) goes
 * through local_temp_kind instead. */
int
local_temp(compiler_t *co, const velo_lang_type_t *type)
{
    return local_append(co, "", 0, type);
}

/* A compiler temporary of a VM-only slot kind: the row no
 * velo_lang_type_t names -- a generator-handle temporary (VELO_VM_KIND_GEN),
 * or a call argument evaluated ahead of its place, whose pushed kind may be
 * the widened FLOAT of an int-typed node. The row's `type` is NULL. */
int
local_temp_kind(compiler_t *co, velo_vm_kind_t kind)
{
    return local_append_kind(co, "", 0, NULL, kind);
}

/* The slot kind of local row @p slot. Every name of a checked body resolves
 * to a row, so an out-of-range slot is a compiler bug (the ANY
 * answer was the checker-less tier's) -- except a failed local_define (out
 * of memory, co->failed set), whose -1 a caller may still pass: ANY there,
 * the compile is already discarded. */
velo_vm_kind_t
local_kind(const compiler_t *co, int slot)
{
    if (slot < 0) {
        assert(co->failed);
        return (velo_vm_kind_t)VELO_LT_ANY;
    }
    assert((size_t)slot < co->chunk->nlocals);
    return co->chunk->locals[slot].slot_kind;
}

/* THE WIDTH-AWARE MOVERS: the compiler picks
 * the one-slot or two-slot form from the static kind, so the VM's hot
 * one-slot arms stay one 8-byte copy. */

/* Push local @p slot at its row's width. */
void
emit_load(compiler_t *co, int slot)
{
    emit(co, kind_is_cell(local_kind(co, slot)) ? VELO_OP_LOAD_W : VELO_OP_LOAD,
         slot);
}

/* Pop into local @p slot at its row's width. */
void
emit_store(compiler_t *co, int slot)
{
    emit(co,
         kind_is_cell(local_kind(co, slot)) ? VELO_OP_STORE_W : VELO_OP_STORE,
         slot);
}

/* Discard the top value of kind @p kind. */
void
emit_pop_kind(compiler_t *co, velo_vm_kind_t kind)
{
    emit(co, kind_is_cell(kind) ? VELO_OP_POP_W : VELO_OP_POP, 0);
}

/* The int on top (0 or 1, a bitwise op over two B2I'd bools) as the bool it
 * stands for. */
void
emit_int_to_bool(compiler_t *co)
{
    emit(co, VELO_OP_CONST, add_const_int(co, 0));
    emit(co, VELO_OP_NE_INT, 0);
}

/* The value on top, of kind @p have, must flow into a position of kind
 * @p want: a BARE value into a CELL position gains its tag (WIDEN -- the
 * cell wrap native's lower_native_expr_to emits); a cell into
 * a cell, or a bare into a bare, is the value as pushed (the kind walker
 * checks the admission). A cell into a BARE position is the narrowing a
 * caller spells itself (emit_load_as); never silently here. */
void
emit_widen_to(compiler_t *co, velo_vm_kind_t have, velo_vm_kind_t want)
{
    if (kind_is_cell(want) && !kind_is_cell(have) &&
        have < VELO_LT_KIND_COUNT) {
        emit(co, VELO_OP_WIDEN, VELO_WIDEN_ARG(have, want));
    }
}

/* Push local @p slot read as kind @p kind: the row's width, then the unwrap
 * (NARROW) when the row is a cell and the use is bare -- the `!` ok value,
 * a pattern's matched variant, a narrowed read (§R7 item 1's narrowing rows).
 * A bare row read as a cell widens. A read at None of a
 * row of another kind is the None CONSTANT: `x = Circle(1)` then
 * `x = None` stores the None into x's pointer (or sum) row -- the store need
 * not move the name -- and a value of type None can only be None, so the
 * read does not load a slot whose kind is not None. */
void
emit_load_as(compiler_t *co, int slot, velo_vm_kind_t kind)
{
    velo_vm_kind_t rk = local_kind(co, slot);
    if (kind == VELO_LT_NONE && rk != VELO_LT_NONE) {
        emit(co, VELO_OP_CONST, add_const_none(co));
        return;
    }
    emit_load(co, slot);
    if (kind_is_cell(rk) && !kind_is_cell(kind) && kind < VELO_LT_KIND_COUNT &&
        kind != VELO_LT_NONE) {
        emit(co, VELO_OP_NARROW, (int32_t)kind);
    } else {
        emit_widen_to(co, rk, kind);
    }
}

/* The chunk's own RETURN: the two-slot form for a cell-kinded return type
 * (velo_chunk_t::ret_wide). */
void
emit_return(compiler_t *co)
{
    emit(co, co->chunk->ret_wide ? VELO_OP_RETURN_W : VELO_OP_RETURN, 0);
}

/* A binding REUSES row @p row at static type @p type: when
 * that is not the type the row last held, record (row, here, type) so the
 * debugger labels the row by the binding site of its latest store, not by its
 * first binding (velo_chunk_t::bind_types). `here` is the chunk position the
 * binding is defined at: at or before its STORE, with no other STORE of the
 * row between the two (a loop variable or capture is defined before its
 * element is pushed). A NULL
 * type (defensive: every checked node carries one) is not noted: the label
 * stays the previous one. */
static void
local_note_bind_type(compiler_t *co, int row, const velo_lang_type_t *type)
{
    velo_chunk_t *ch = co->chunk;
    const velo_lang_type_t *t = cc_resolve_tvar(type);
    if (t == NULL) {
        return;
    }
    const velo_lang_type_t *last = ch->locals[row].type;
    for (size_t i = ch->nbind_types; i > 0; i--) {
        if (ch->bind_types[i - 1].row == (uint32_t)row) {
            last = ch->bind_types[i - 1].type;
            break;
        }
    }
    if (last == t) {
        return;
    }
    if (ch->nbind_types == ch->bind_types_cap) {
        size_t newcap = ch->bind_types_cap == 0 ? 4 : ch->bind_types_cap * 2;
        struct velo_bind_type *grown =
            realloc(ch->bind_types, newcap * sizeof(*grown));
        if (grown == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return;
        }
        ch->bind_types = grown;
        ch->bind_types_cap = newcap;
    }
    ch->bind_types[ch->nbind_types++] = (struct velo_bind_type){
        .row = (uint32_t)row, .pc = (uint32_t)ch->count, .type = t};
}

/* Find or assign a slot for @p name with static type @p type and slot kind
 * @p kind; returns the slot (-1 on OOM). The NEWEST row of the name is
 * reused when its kind ADMITS the new binding's (velo_lang_vm_kind_admits:
 * the same bare class; a None into a pointer row; a cell into a CELL row);
 * else an OLDER row of the binding's own
 * class (local_get_class, a retype back to an earlier kind);
 * otherwise the binding gets a FRESH row:
 * a RETYPE of an inferred local (`s = "a"`
 * then `s = 5`; a struct then a sum) is a new slot, as native gives it a
 * new C variable, so every row has one static kind for its whole life and
 * the debugger reads each by its own. A row's type is the first binding of
 * its class (the one that created it), exactly as `first_defined_at` is that
 * binding's pc. */
int
local_define_kind(compiler_t *co, const char *name, uint32_t len,
                  const velo_lang_type_t *type, velo_vm_kind_t kind)
{
    int existing = local_get(co, name, len);
    if (existing >= 0) {
        velo_vm_kind_t rk = co->chunk->locals[existing].slot_kind;
        /* A row takes a binding its class admits (a None into a pointer
         * row, a sum into a cell row). A CELL row does not absorb a BARE
         * binding: the binding's kind is the type the checker
         * stamped it at (an inferred local's retype is the value's own type,
         * an annotated sum local's assignment the sum), so a bare binding
         * of a cell-typed name does not exist, and absorbing one put the
         * value where no use of its kind reads. Every reuse notes the
         * binding's type for the debugger. */
        if (velo_lang_vm_kind_admits(rk, kind)) {
            local_note_bind_type(co, existing, type);
            return existing;
        }
        /* An OLDER row of the binding's class: the retype
         * restores a kind the name already has a row for, and a use stamped
         * that kind reads that row (local_get_kind) -- so the store goes
         * there too, never into a second row of the class. */
        int same = local_get_class(co, name, len, kind);
        if (same >= 0) {
            local_note_bind_type(co, same, type);
            return same;
        }
    }
    return local_append_kind(co, name, len, type, kind);
}

/* local_define_kind with the slot kind the type names. */
int
local_define(compiler_t *co, const char *name, uint32_t len,
             const velo_lang_type_t *type)
{
    return local_define_kind(co, name, len, type, type_slot_kind(type));
}

/* Trim the chunk's slot table to what it holds, once the body is emitted.
 * WORTH DOING because the table is UNCONDITIONAL and the growth is by
 * doubling from 8, while the mean function has 2.4 slots: measured over
 * `examples/`, the corpus held 4,016 rows of capacity for 1,602 rows of data —
 * 96 KB instead of 38 KB, two and a half times the cost DEC-D0-DEBUGINFO (a)
 * was argued on. A failed shrink keeps the oversized block, which is correct,
 * just not smaller. */
void
local_table_trim(velo_chunk_t *ch)
{
    if (ch->nlocals == ch->locals_cap) {
        return;
    }
    if (ch->nlocals == 0) {
        /* realloc(p, 0) is implementation-defined; free is not. */
        free(ch->locals);
        ch->locals = NULL;
        ch->locals_cap = 0;
        return;
    }
    velo_local_entry_t *trimmed =
        realloc(ch->locals, ch->nlocals * sizeof(*trimmed));
    if (trimmed != NULL) {
        ch->locals = trimmed;
        ch->locals_cap = ch->nlocals;
    }
}

/* Backpatch a forward jump (emitted with a placeholder arg) to land at the next
 * instruction to be emitted. */
void
patch_jump(compiler_t *co, int jump_at)
{
    if (jump_at >= 0) {
        co->chunk->code[jump_at].arg = (int32_t)co->chunk->count;
    }
}
