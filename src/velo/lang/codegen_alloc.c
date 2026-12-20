/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_REBIND */
#include "velo/lang/type.h"

/* ---- name allocation ----------------------------
 *
 * One C variable per (name, declared identity): the linear body BUILD walks
 * bindings in source order; a binding REUSES the newest allocation of its
 * name whose declaration can represent it (sound because a binding fully
 * re-initializes before any use reads it — the checker's loop back-edge
 * re-check rejects the one shape where that argument would fail (a
 * top-of-body use of a name rebound mid-body at another type) — and what keeps
 * non-rebinding programs byte-identical), else mints `x___R___2`, `x___R___3`,
 * … Uses resolve to the path-current allocation, saved/restored around
 * mutually- exclusive arms exactly as the checker's branch merge — which
 * guarantees every accepted use sees ONE type, making the resolution
 * well-defined. */

void
cg_alloc_reset(cg_t *cg)
{
    cg->alloc_head = NULL;
    cg->alloc_tail = NULL;
    cg->alloc_cur = NULL;
    cg->n_alloc_cur = 0;
    cg->alloc_cur_cap = 0;
    cg->alloc_active = true;
}

void
cg_alloc_off(cg_t *cg)
{
    cg->alloc_active = false;
    cg->alloc_head = NULL;
    cg->alloc_tail = NULL;
    cg->alloc_cur = NULL;
    cg->n_alloc_cur = 0;
    cg->alloc_cur_cap = 0;
}

static cg_alloc_cur_t *
cg_alloc_cur_find(cg_t *cg, const char *name, uint32_t len)
{
    for (int i = 0; i < cg->n_alloc_cur; i++) {
        if (cg->alloc_cur[i].len == len &&
            memcmp(cg->alloc_cur[i].name, name, len) == 0) {
            return &cg->alloc_cur[i];
        }
    }
    return NULL;
}

static cg_alloc_cur_t *
cg_alloc_cur_slot(cg_t *cg, const char *name, uint32_t len)
{
    cg_alloc_cur_t *slot = cg_alloc_cur_find(cg, name, len);
    if (slot != NULL) {
        return slot;
    }
    if (cg->n_alloc_cur == cg->alloc_cur_cap) {
        int cap = cg->alloc_cur_cap == 0 ? 8 : cg->alloc_cur_cap * 2;
        cg_alloc_cur_t *grown =
            velo_arena_alloc(&cg->cx_arena, (size_t)cap * sizeof *grown);
        if (grown == NULL) {
            cg_fail(cg, NULL, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
            return NULL;
        }
        if (cg->n_alloc_cur > 0) {
            memcpy(grown, cg->alloc_cur,
                   (size_t)cg->n_alloc_cur * sizeof *grown);
        }
        cg->alloc_cur = grown;
        cg->alloc_cur_cap = cap;
    }
    slot = &cg->alloc_cur[cg->n_alloc_cur++];
    slot->name = name;
    slot->len = len;
    slot->cur = NULL;
    return slot;
}

/* THE ONE TEST of "names resolve against a FRAME's members": a
 * frame (async run_fn / lazy generator step) is being emitted and the SYNC
 * engine is not active. Read by cg_alloc_bind (a write) and
 * cg_alloc_use_typed (a read: the IDENT case, a `+=` target, a lambda's
 * capture site) -- every allocation entry point that has a frame mode. */
static bool
cg_alloc_in_frame(const cg_t *cg)
{
    return !cg->alloc_active && cg->frame_decl != NULL;
}

/* A FRAME's binding: no allocation is minted -- the frame's
 * members were declared from cg_frame_collect_idents (asked through the
 * per-frame memo, cg_frame_idents_of) before the body was
 * built -- so the binding resolves to the member its identity lives in (an
 * arena record carrying that ordinal, for cg_alloc_spelling), or NULL for the
 * bare one. Not linked into alloc_head: a frame hoists no declarations. */
static cg_alloc_t *
cg_alloc_frame_bind(cg_t *cg, const char *name, uint32_t len, cg_ctype_t ct,
                    const velo_ast_node_t *sdecl,
                    const struct velo_lang_type *lt)
{
    const struct cg_frame_idents *all = cg_frame_idents_of(cg, name, len);
    if (all->count <= 1) {
        return NULL;
    }
    struct local_ident want = {ct, sdecl, false, lt};
    int ord = cg_frame_ordinal(all, &want);
    if (ord == 0) {
        cg_fail(cg, cg->frame_decl, VELO_CG_UNSUPPORTED,
                "internal: a frame local is bound at an identity the frame "
                "did not collect (gate/emitter drift)");
        return NULL;
    }
    if (ord == 1) {
        return NULL;
    }
    cg_alloc_t *a = velo_arena_alloc(&cg->cx_arena, sizeof *a);
    if (a == NULL) {
        cg_fail(cg, NULL, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return NULL;
    }
    *a = (cg_alloc_t){name, len, ord, (int)ct, sdecl, lt, false, NULL};
    return a;
}

/* Bind @p name at the given identity: reuse the newest absorbing allocation,
 * else mint the next ordinal. Inside a FRAME (cg->frame_decl, never with the
 * sync engine active) the member that identity lives in. Returns NULL when
 * allocation is inactive (or the frame's member is the bare one). */
cg_alloc_t *
cg_alloc_bind(cg_t *cg, const char *name, uint32_t len, cg_ctype_t ct,
              const velo_ast_node_t *sdecl, const struct velo_lang_type *lt)
{
    if (cg_alloc_in_frame(cg)) {
        return cg_alloc_frame_bind(cg, name, len, ct, sdecl, lt);
    }
    if (!cg->alloc_active) {
        return NULL;
    }
    cg_alloc_t *best = NULL;
    int count = 0;
    for (cg_alloc_t *a = cg->alloc_head; a != NULL; a = a->next) {
        if (a->len != len || memcmp(a->name, name, len) != 0) {
            continue;
        }
        count++;
        struct local_ident d = {(cg_ctype_t)a->ct, a->sdecl, false, a->ltype};
        struct local_ident l = {ct, sdecl, false, lt};
        if (local_decl_represents(&d, &l)) {
            best = a; /* newest absorbing allocation wins */
        }
    }
    if (best == NULL) {
        best = velo_arena_alloc(&cg->cx_arena, sizeof *best);
        if (best == NULL) {
            cg_fail(cg, NULL, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
            return NULL;
        }
        *best =
            (cg_alloc_t){name, len, count + 1, (int)ct, sdecl, lt, false, NULL};
        if (cg->alloc_tail != NULL) {
            cg->alloc_tail->next = best;
        } else {
            cg->alloc_head = best;
        }
        cg->alloc_tail = best;
    }
    cg_alloc_cur_t *slot = cg_alloc_cur_slot(cg, name, len);
    if (slot != NULL) {
        slot->cur = best;
    }
    return best;
}

/* A parameter is its name's first allocation: the C declaration is the
 * parameter itself (never hoisted), so a compatible body re-binding reuses
 * it and an incompatible one mints ordinal 2. */
void
cg_alloc_seed_param(cg_t *cg, const char *name, uint32_t len, cg_ctype_t ct,
                    const velo_ast_node_t *sdecl,
                    const struct velo_lang_type *lt)
{
    cg_alloc_t *a = cg_alloc_bind(cg, name, len, ct, sdecl, lt);
    if (a != NULL) {
        a->is_param = true;
    }
}

cg_alloc_t *
cg_alloc_use(cg_t *cg, const char *name, uint32_t len)
{
    if (!cg->alloc_active) {
        return NULL;
    }
    cg_alloc_cur_t *slot = cg_alloc_cur_find(cg, name, len);
    return slot != NULL ? slot->cur : NULL;
}

cx_node_t *
cg_alloc_use_typed(cg_t *cg, const char *name, uint32_t len,
                   const struct local_ident *want)
{
    if (cg_alloc_in_frame(cg)) {
        return cg_frame_spelling(cg, name, len, want);
    }
    return cg_alloc_spelling(cg, cg_alloc_use(cg, name, len), name, len);
}

cx_node_t *
cg_alloc_use_ident(cg_t *cg, const velo_ast_node_t *ident)
{
    struct velo_lang_type scratch;
    struct local_ident want = cg_ident_identity(ident, &scratch);
    return cg_alloc_use_typed(cg, ident->text, ident->text_len, &want);
}

/* The C spelling of an allocation (or the plain name when none applies):
 * ordinal 1 keeps the source spelling (through the keyword-suffixing ident
 * path — byte-identical for every non-rebinding program); a later ordinal is
 * `name___R___<ordinal>`, unforgeable by the lexer's joint reservation. */
cx_node_t *
cg_alloc_spelling(cg_t *cg, const cg_alloc_t *a, const char *name, uint32_t len)
{
    if (a == NULL || a->ordinal == 1) {
        return cx_ident(cg, name, len);
    }
    return cx_textf(cg, "%.*s" VELO_MANGLE_JOINT_REBIND "%d", (int)a->len,
                    a->name, a->ordinal);
}

void
cg_alloc_save(cg_t *cg, cg_alloc_save_t *sv)
{
    sv->entries = NULL;
    sv->count = 0;
    if (!cg->alloc_active || cg->n_alloc_cur == 0) {
        return;
    }
    sv->entries = velo_arena_alloc(&cg->cx_arena, (size_t)cg->n_alloc_cur *
                                                      sizeof *sv->entries);
    if (sv->entries == NULL) {
        cg_fail(cg, NULL, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return;
    }
    memcpy(sv->entries, cg->alloc_cur,
           (size_t)cg->n_alloc_cur * sizeof *sv->entries);
    sv->count = cg->n_alloc_cur;
}

void
cg_alloc_restore(cg_t *cg, const cg_alloc_save_t *sv)
{
    if (!cg->alloc_active) {
        return;
    }
    if (sv->count > 0) {
        memcpy(cg->alloc_cur, sv->entries,
               (size_t)sv->count * sizeof *cg->alloc_cur);
    }
    cg->n_alloc_cur = sv->count;
}

/* After mutually-exclusive arms (current table = the LAST arm's exit): a name
 * whose exits agree keeps its allocation; a name only one path bound keeps
 * that path's (the checker's one-path-survives rule); a divergence falls back
 * to the entry state — any use after it is checker-poisoned, so the value is
 * never read. */
void
cg_alloc_merge(cg_t *cg, const cg_alloc_save_t *other_exit,
               const cg_alloc_save_t *entry)
{
    if (!cg->alloc_active) {
        return;
    }
    for (int i = 0; i < other_exit->count; i++) {
        const cg_alloc_cur_t *te = &other_exit->entries[i];
        cg_alloc_cur_t *slot = cg_alloc_cur_slot(cg, te->name, te->len);
        if (slot == NULL || slot->cur == te->cur) {
            continue;
        }
        if (slot->cur == NULL) {
            slot->cur = te->cur; /* bound on the other path only */
            continue;
        }
        cg_alloc_t *fallback = NULL;
        for (int j = 0; j < entry->count; j++) {
            if (entry->entries[j].len == te->len &&
                memcmp(entry->entries[j].name, te->name, te->len) == 0) {
                fallback = entry->entries[j].cur;
                break;
            }
        }
        slot->cur = fallback;
    }
}
