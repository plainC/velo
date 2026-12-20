/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file compiler_stmt.c
 * @brief VM compiler: blocks, patterns and match, statements.
 *
 * Blocks and Domain bodies, pattern tests and `match`, compound assignment,
 * the generator `for` helper, and the statement switch compile_stmt_core with
 * its position-stamping wrapper compile_stmt.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/bytecode.h"
#include "velo/lang/cancel_plan.h"    /* the cancel chain */
#include "velo/lang/chan_bind_plan.h" /* velo_lang_chan_binding_releases */
#include "velo/lang/compiler_internal.h"
#include "velo/lang/escape.h"     /* velo_lang_store_keep_t */
#include "velo/lang/exit_plan.h"  /* every escape's obligations */
#include "velo/lang/fault_plan.h" /* every statement's fault position (S5) */
#include "velo/lang/gen_plan.h"   /* the NAME row, the S1 recorder */
#include "velo/lang/slot.h" /* velo_lang_slot_kind_of_type (container stamps), _bare_tag */
#include "velo/lang/struct.h" /* the layout stamps */
#include "velo/lang/token.h"
#include "velo/lang/type.h"

static void compile_head(compiler_t *co, const velo_ast_node_t *head);

/* Compile every statement of @p block in order. A block is a DEFER
 * SCOPE: its own armed defers emit at its fall-through (LIFO, a
 * non-error exit) and pop — at the task body's top level that end sits
 * exactly where the old task-exit emission did (and the pop makes the
 * fall-off-end edge a no-op, so nothing doubles); a return/fail/`!`
 * inside emitted ALL armed defers before this end is reached. A defer
 * BODY is also compiled through here, but a defer cannot arm at a defer
 * body's own top level (the checker's rule over the expanded body —
 * "'defer' inside a defer body is not supported"). A defer in
 * a NESTED block of the body (a `with`'s close-defer) arms and runs at that
 * block's own exit, so the recursion stays bounded. It CAN re-enter through a
 * break/continue leaving the body, which is rejected by the
 * checker, and refused loudly here (defer_emit_n_loops) as a backstop. */
void
compile_block(compiler_t *co, const velo_ast_node_t *block)
{
    int mark = co->n_defers;
    int32_t block_fault = co->fault_cur;
    for (size_t i = 0; i < block->items.count && !co->failed; i++) {
        compile_stmt(co, block->items.items[i]);
    }
    if (co->fault_forced && co->fault_cur != block_fault) {
        co->fault_cur = block_fault; /* the block's armed defers are done */
        fault_note(co, block_fault);
    }
    if (!co->failed && co->n_defers > mark) {
        const velo_ast_node_t *rec = exit_rec_enter(co, block);
        emit_fallthrough_defers(co, mark);
        co->exit_rec_key = rec;
        co->n_defers = mark;
    }
}

/* A `with Domain()` body (@p with's), whose FALL-THROUGH is an exit of the
 * plan: the statements, then that exit's obligations — the
 * body's own armed defers LIFO, non-error, then the scope's DOMAIN_JOIN,
 * keyed on (this WITH, its depth) (§4.3) — and the body's defers popped. A
 * body that always diverts first still gets them (the plan marks the exit
 * dead; emitted, never run — as every block's fall-through). */
static void
compile_domain_body(compiler_t *co, const velo_ast_node_t *with)
{
    const velo_ast_node_t *block = with->b;
    int mark = co->n_defers;
    for (size_t i = 0; i < block->items.count && !co->failed; i++) {
        compile_stmt(co, block->items.items[i]);
    }
    const velo_lang_exit_t *x = plan_exit(co, with);
    if (co->failed) {
        co->n_defers = mark;
        return;
    }
    bool joined = false;
    const velo_ast_node_t *rec = NULL;
    bool keyed = false;
    for (uint32_t k = 0; k < x->count && !co->failed; k++) {
        const velo_lang_exit_ob_t *ob = &co->xplan->obs[x->first + k];
        if (ob->kind == VELO_LANG_EXIT_OB_DEFER) {
            if (!keyed) {
                /* S0 recorder: the defers are the BLOCK's fall-through. */
                rec = exit_rec_enter(co, block);
                keyed = true;
            }
            emit_one_defer(co, ob->node, fault_next_of(co, ob));
            continue;
        }
        if (keyed) {
            co->exit_rec_key = rec;
            keyed = false;
        }
        if (ob->kind == VELO_LANG_EXIT_OB_JOIN && !joined &&
            k + 1 == x->count) {
            emit_join_park_owing(co, with, (int)ob->scope,
                                 fault_next_of(co, ob));
            joined = true;
            continue;
        }
        co_fail(co, VELO_ERROR_LANG_RUNTIME, with,
                "internal: a Domain fall-through the exit plan does not "
                "shape as defers then one join");
    }
    if (keyed) {
        co->exit_rec_key = rec;
    }
    if (!joined && !co->failed) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, with,
                "internal: the exit plan has no join for this Domain");
    }
    co->n_defers = mark;
}

/* Patch every JUMP threaded into a loop's break chain to the loop's end (the
 * current PC). Each chained JUMP holds the previous break's index in its
 * operand; walk the chain, overwriting each with the end target. */
static void
patch_break_chain(compiler_t *co, int chain)
{
    int end = (int)co->chunk->count;
    while (chain >= 0) {
        int next = co->chunk->code[chain].arg;
        co->chunk->code[chain].arg = end;
        chain = next;
    }
}

/* The captures of one match arm's pattern. A capture stores into its
 * name's SHADOW temp while the pattern is tested, and pat_binds_flush copies
 * every shadow into its name only once the whole pattern matched: a pattern
 * failing part-way binds nothing (README "Local bindings must be definitely
 * assigned": a failed pattern is a path that skips the binding), as native's
 * test-then-bind arms do. One shadow per name, so an or-pattern's
 * alternatives share it. */
typedef struct {
    const velo_ast_node_t *capture; /* the name's first capture pattern */
    int shadow;                     /* its temp */
} pat_bind_t;

typedef struct {
    pat_bind_t *items;
    size_t count;
    size_t cap;
} pat_binds_t;

static void compile_pattern_test(compiler_t *co, int val_slot,
                                 const velo_ast_node_t *pat, int *fail_chain,
                                 pat_binds_t *binds);

/* The shadow temp of capture @p pat's name in @p binds, made on its first
 * capture; -1 with co->failed set on an allocation failure. */
static int
pat_binds_shadow(compiler_t *co, pat_binds_t *binds, const velo_ast_node_t *pat)
{
    for (size_t i = 0; i < binds->count; i++) {
        const velo_ast_node_t *c = binds->items[i].capture;
        if (c->text_len == pat->text_len &&
            memcmp(c->text, pat->text, pat->text_len) == 0) {
            return binds->items[i].shadow;
        }
    }
    if (binds->count == binds->cap) {
        size_t ncap = binds->cap == 0 ? 4 : binds->cap * 2;
        pat_bind_t *grown = realloc(binds->items, ncap * sizeof(*grown));
        if (grown == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, pat,
                    "out of memory compiling a match pattern");
            return -1;
        }
        binds->items = grown;
        binds->cap = ncap;
    }
    int shadow = local_temp(co, pat->rtype);
    if (co->failed) {
        return -1;
    }
    binds->items[binds->count].capture = pat;
    binds->items[binds->count].shadow = shadow;
    binds->count++;
    return shadow;
}

/* The matched pattern's binds: each shadow into its name's own slot. */
static void
pat_binds_flush(compiler_t *co, const pat_binds_t *binds)
{
    for (size_t i = 0; i < binds->count && !co->failed; i++) {
        const velo_ast_node_t *cap = binds->items[i].capture;
        int slot = local_define(co, cap->text, cap->text_len, cap->rtype);
        if (co->failed) {
            return;
        }
        int shadow = binds->items[i].shadow;
        emit_load(co, shadow);
        emit_widen_to(co, local_kind(co, shadow), local_kind(co, slot));
        emit_store(co, slot);
    }
}

/* Emit `<subject> == <literal>` for a literal pattern @p pat, leaving a bool on
 * TOS. The subject (in local @p val_slot) and literal @p pat->a are the SAME
 * comparability class here — a cross-class pair is folded away as
 * never-matching by the caller — so the comparison lowers to a TYPED, tag-free
 * op (there is no generic tag-dispatched EQ): EQ_INT for an int-like pair (bool
 * -> int via B2I), EQ_FLOAT for a float-involved pair (widening the int side
 * with I2F, as compile_binary does), EQ_STR for strings, EQ_REF for references
 * (incl. None, a NULL pointer). */
/* The type a sequence / mapping sub-pattern @p sub binds at position @p i of
 * the subject in slot @p val_slot: the sub-pattern's own
 * recorded type (a capture, a literal, a nested struct pattern --
 * check_pattern stamps PAT_STRUCT too), else -- `_`, a list-subject
 * sequence, a mapping or an or-pattern, which the checker stamps with
 * nothing -- the subject's: a tuple's position, a list's
 * element, a dict's value. NULL (unchecked) when neither is known. */
static const velo_lang_type_t *
pattern_elem_type(const compiler_t *co, int val_slot,
                  const velo_ast_node_t *sub, size_t i)
{
    if (sub->rtype != NULL) {
        return sub->rtype;
    }
    const velo_lang_type_t *st =
        cc_resolve_tvar(co->chunk->locals[val_slot].type);
    if (st == NULL) {
        return NULL;
    }
    if (st->kind == VELO_LT_TUPLE && i < st->nelems) {
        return cc_resolve_tvar(st->elems[i]);
    }
    return cc_resolve_tvar(st->elem);
}

static void
compile_pattern_eq(compiler_t *co, int val_slot, const velo_ast_node_t *pat)
{
    const velo_ast_node_t *lit = pat->a;
    bool s_flt = node_is_float(pat), l_flt = node_is_float(lit);
    bool s_bool = node_is_bool(pat), l_bool = node_is_bool(lit);
    bool s_intlike =
        node_is_int(pat) || s_bool || node_is_enum(pat) || node_is_char(pat);
    bool l_intlike =
        node_is_int(lit) || l_bool || node_is_enum(lit) || node_is_char(lit);
    bool mixed = (s_intlike && l_flt) || (s_flt && l_intlike);
    bool ref = node_is_ref(pat) && node_is_ref(lit);
    /* A sum / protocol subject is a two-slot cell and EQ_REF compares OBJECT
     * pointers, so a reference pair reads the subject narrowed to its object
     * (a None cell's object is NULL), as compile_binary narrows `s == None`. */
    velo_vm_kind_t sk = node_slot_kind(pat);
    velo_vm_kind_t load = ref && kind_is_cell(sk) ? VELO_LT_STRUCT : sk;
    emit_load_as(co, val_slot, load); /* subject */
    if (s_bool) {
        emit(co, VELO_OP_B2I, 0);
    }
    if (mixed && s_intlike) {
        emit(co, VELO_OP_I2F, 0);
    }
    compile_expr(co, lit); /* literal */
    if (l_bool) {
        emit(co, VELO_OP_B2I, 0);
    }
    if (mixed && l_intlike) {
        emit(co, VELO_OP_I2F, 0);
    }
    int eq = (s_intlike && l_intlike)                       ? VELO_OP_EQ_INT
             : ((s_flt && l_flt) || mixed)                  ? VELO_OP_EQ_FLOAT
             : (node_is_string(pat) && node_is_string(lit)) ? VELO_OP_EQ_STR
             : ref                                          ? VELO_OP_EQ_REF
                                                            : -1;
    if (eq < 0) {
        /* Unreachable: same-class covers int/float/str/ref, and cross-class is
         * folded. A bare/unrecorded operand would land here, which the checker
         * rejects. Fail loudly — there is no generic tag-dispatched EQ. */
        co_fail(co, VELO_ERROR_LANG_RUNTIME, pat,
                "literal pattern with no static type");
        return;
    }
    emit(co, (velo_opcode_t)eq, 0);
}

/* The slot a sequence or mapping pattern reads: @p val_slot itself, or for a
 * fallible subject (`T ! E`) a temp holding its ok half. The arm is only
 * reached once the ok test passed (compile_match). */
static int
eu_ok_view(compiler_t *co, int val_slot)
{
    const velo_lang_type_t *st =
        cc_resolve_tvar(co->chunk->locals[val_slot].type);
    if (st == NULL || st->kind != VELO_LT_ERRUNION) {
        return val_slot;
    }
    const velo_lang_type_t *ok = cc_resolve_tvar(st->elem);
    int ok_slot = local_temp(co, ok);
    if (co->failed) {
        return val_slot;
    }
    emit_load_as(co, val_slot, velo_lang_slot_kind_of_type(ok));
    emit_store(co, ok_slot);
    return ok_slot;
}

/* Emit a test of the value in local @p val_slot against @p pat: store each
 * capture into its name's shadow in @p binds (the caller binds them once the
 * whole pattern matched), and on a mismatch emit a JUMP threaded into
 * @p *fail_chain (patched to the next arm by the caller). Recurses for struct
 * sub-patterns. */
static void
compile_pattern_test(compiler_t *co, int val_slot, const velo_ast_node_t *pat,
                     int *fail_chain, pat_binds_t *binds)
{
    switch ((velo_ast_pat_kind_t)pat->aux) {
    case VELO_AST_PAT_WILDCARD:
        return; /* always matches, binds nothing */
    case VELO_AST_PAT_CAPTURE: {
        /* The checker stamps a capture pattern with the type it binds
         * (typecheck_stmt_pattern.c's PAT_CAPTURE arm), for exactly this kind
         * of consumer — codegen's native_local_type reads the same field. */
        int slot = pat_binds_shadow(co, binds, pat);
        if (co->failed) {
            return;
        }
        /* The subject slot read as the type the capture binds (a sum /
         * union subject narrowed by the tests before it: the unwrap),
         * into the name's shadow at its width. */
        emit_load_as(co, val_slot, node_slot_kind(pat));
        emit_widen_to(co, node_slot_kind(pat), local_kind(co, slot));
        emit_store(co, slot);
        return;
    }
    case VELO_AST_PAT_REFINE:
        /* UNREACHABLE BY CONTRACT, and explicit anyway. The check expands a
         * refinement pattern into a plain capture plus a
         * guard, and this backend's entry point re-checks by contract — so
         * one cannot arrive here. Without the arm it would fall off the
         * switch, matching unconditionally and binding NOTHING, and the arm
         * body would then read an uninitialised slot: silent, and wrong in
         * the unsound direction. The C backend's gates decline it already
         * (their `default: return false`), which is the same posture said in
         * the shape that file speaks. */
        co_fail(co, VELO_ERROR_LANG_RUNTIME, pat,
                "a refinement pattern must be expanded by the type check");
        return;
    case VELO_AST_PAT_LITERAL: {
        if (pattern_never_matches(pat)) {
            /* A provably type-mismatched literal never matches — skip straight
             * to the fail chain, no runtime (tag-dispatched) comparison. */
            int j = emit(co, VELO_OP_JUMP, *fail_chain);
            *fail_chain = j;
            return;
        }
        compile_pattern_eq(co, val_slot, pat); /* leaves a bool on TOS */
        int j = emit(co, VELO_OP_JUMP_IF_FALSE_BOOL, *fail_chain);
        *fail_chain = j;
        return;
    }
    case VELO_AST_PAT_STRUCT: {
        /* The struct the checker matched (its stamp); on a
         * program-less compile a dotted pattern `mod.Name(…)` (pat->a = the
         * module IDENT) resolves by module id, a bare name by scope. */
        const velo_ast_node_t *sdecl =
            co->checked ? pat->resolved_decl
            : pat->a != NULL
                ? module_struct_lookup(co, pat->a->text, pat->a->text_len,
                                       pat->text, pat->text_len)
                : co_struct_lookup(co, pat->text, pat->text_len);
        if (sdecl == NULL) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, pat,
                    "unknown struct '%.*s' in a pattern", (int)pat->text_len,
                    pat->text);
            return;
        }
        int di = add_sdecl(co, sdecl);
        if (co->failed) {
            return;
        }
        emit_load(co, val_slot);
        emit(co, VELO_OP_MATCH_TYPE,
             VELO_MATCH_TYPE_ARG(di, kind_is_cell(local_kind(co, val_slot))));
        /* pushes a bool */
        int j = emit(co, VELO_OP_JUMP_IF_FALSE_BOOL, *fail_chain);
        *fail_chain = j;
        /* Bind each field (extract into a temp local, recurse). A nested
         * struct sub-pattern carries the checker's stamp (the field type with
         * the subject's instance arguments substituted) and is
         * read above; `_`, a list-subject sequence, a mapping and an or-pattern
         * have no recorded type of their own, and their temp is typed by the
         * matched layout's FIELD, resolved through the
         * subject's type arguments. */
        const velo_lang_struct_layout_t *play =
            pat->items.count > 0
                ? layout_for(co, sdecl, pat, co->chunk->locals[val_slot].type)
                : NULL;
        for (size_t i = 0; i < pat->items.count && !co->failed; i++) {
            const velo_lang_type_t *ft = pat->items.items[i]->rtype;
            if (ft == NULL && play != NULL && i < play->nfields) {
                ft = play->ftypes[i];
            }
            int fslot = local_temp(co, ft);
            if (co->failed) {
                return;
            }
            /* The matched variant, read as a STRUCT (the unwrap):
             * MATCH_TYPE above proved it. */
            emit_load_as(co, val_slot, VELO_LT_STRUCT);
            /* The sub-pattern's recorded type is the FIELD's (NULL -> ANY):
             * check_pattern records the SUBJECT type on a literal sub-pattern
             * (`case S("a", _)` on an int field records int, not str), and a
             * capture records its bound base type. Were a literal ever to
             * record its own type, this site kind would abort a valid
             * mismatched-literal pattern -- take the field's declared type
             * then. */
            emit(co, VELO_OP_GET_FIELD, field_arg(co, pat, (int)i, ft));
            emit_store(co, fslot);
            compile_pattern_test(co, fslot, pat->items.items[i], fail_chain,
                                 binds);
        }
        if (pat->b != NULL && !co->failed) {
            /* A variant pattern's binding: the matched object itself, read
             * as the variant MATCH_TYPE proved (the capture's unwrap). */
            compile_pattern_test(co, val_slot, pat->b, fail_chain, binds);
        }
        return;
    }
    case VELO_AST_PAT_OR: {
        /* Alternatives are literals or struct / tuple patterns, which may
         * bind (checker-enforced: every alternative the same names at the
         * same types). Match on the first equal one, else fall into the fail
         * chain. */
        int matched_chain = -1;
        for (size_t i = 0; i < pat->items.count && !co->failed; i++) {
            const velo_ast_node_t *alt = pat->items.items[i];
            if (alt->aux == VELO_AST_PAT_SEQUENCE ||
                alt->aux == VELO_AST_PAT_STRUCT) {
                /* The ordinary struct / tuple test, with a PRIVATE fail
                 * chain: a mismatch falls to the next alternative, a match
                 * jumps to the arm. Every alternative stores its captures
                 * into the names' shared shadows (pat_binds_t), so the
                 * matched alternative is the last to store; a shadow takes
                 * the name's first capture's type, which is safe while the
                 * checker binds a name at one type in every alternative. */
                int alt_fail = -1;
                compile_pattern_test(co, val_slot, alt, &alt_fail, binds);
                matched_chain = emit(co, VELO_OP_JUMP, matched_chain);
                patch_break_chain(co, alt_fail);
                continue;
            }
            if (pattern_never_matches(alt)) {
                continue; /* a provably-mismatched alternative can never match;
                             emit nothing (no tag-dispatched EQ) */
            }
            compile_pattern_eq(co, val_slot, alt); /* the alt carries the
                                                      subject type too */
            int jf =
                emit(co, VELO_OP_JUMP_IF_FALSE_BOOL, 0);    /* != -> next alt */
            int jm = emit(co, VELO_OP_JUMP, matched_chain); /* == -> matched */
            matched_chain = jm;
            patch_jump(co, jf);
        }
        int jfail = emit(co, VELO_OP_JUMP, *fail_chain); /* none matched */
        *fail_chain = jfail;
        patch_break_chain(co, matched_chain); /* matched: lands here */
        return;
    }
    case VELO_AST_PAT_SEQUENCE: {
        /* A list/tuple of exactly N elements; then bind each element. */
        val_slot = eu_ok_view(co, val_slot);
        if (co->failed) {
            return;
        }
        emit_load(co, val_slot);
        emit(co, VELO_OP_MATCH_SEQ,
             (int32_t)pat->items.count); /* pushes bool */
        int j = emit(co, VELO_OP_JUMP_IF_FALSE_BOOL, *fail_chain);
        *fail_chain = j;
        for (size_t i = 0; i < pat->items.count && !co->failed; i++) {
            /* The element's type: the sub-pattern's recorded one, else (a
             * nested pattern, `_`) the subject's position / element type. */
            const velo_lang_type_t *et =
                pattern_elem_type(co, val_slot, pat->items.items[i], i);
            int eslot = local_temp(co, et);
            if (co->failed) {
                return;
            }
            emit_load(co, val_slot);
            emit(co, VELO_OP_CONST, add_const_int(co, (int64_t)i));
            /* val[i]: a sequence pattern matches a list */
            emit_rk(
                co, VELO_OP_INDEX,
                VELO_INDEX_ARG(VELO_LT_LIST, velo_lang_slot_kind_of_type(et)),
                (velo_vm_kind_t)velo_lang_slot_kind_of_type(et));
            emit_store(co, eslot);
            compile_pattern_test(co, eslot, pat->items.items[i], fail_chain,
                                 binds);
        }
        return;
    }
    case VELO_AST_PAT_MAPPING: {
        val_slot = eu_ok_view(co, val_slot);
        if (co->failed) {
            return;
        }
        /* A mapping pattern must contain each key; bind each value (val[key]).
         * The checker rejects a mapping pattern on a non-dict subject and a
         * dict is non-nullable, so the subject is always a dict here -- no kind
         * test is emitted (an empty `{}` therefore matches any dict). */
        for (size_t i = 0; i + 1 < pat->items.count && !co->failed; i += 2) {
            /* Evaluate the key ONCE into a temp, then
             * use it for both the has-key test and the lookup.
             */
            /* a `T | None` keyed subject's key is its widened cell */
            const velo_lang_type_t *st =
                cc_resolve_tvar(co->chunk->locals[val_slot].type);
            const velo_lang_type_t *skt =
                st != NULL ? cc_resolve_tvar(st->key) : NULL;
            bool key_cell = skt != NULL && skt->kind == VELO_LT_OPTIONAL;
            int ktemp =
                local_temp(co, key_cell ? skt : pat->items.items[i]->rtype);
            if (co->failed) {
                return;
            }
            compile_expr(co, pat->items.items[i]); /* the key */
            if (key_cell) {
                emit_widen_to(co, pushed_value_kind(pat->items.items[i]),
                              VELO_LT_OPTIONAL);
            }
            emit_store(co, ktemp);
            emit_load(co, val_slot);
            emit_load(co, ktemp);
            emit(co, VELO_OP_MATCH_HASKEY,
                 VELO_KEY_CELL_ARG(0, key_cell)); /* pushes a bool */
            int j = emit(co, VELO_OP_JUMP_IF_FALSE_BOOL, *fail_chain);
            *fail_chain = j;
            const velo_lang_type_t *vt =
                pattern_elem_type(co, val_slot, pat->items.items[i + 1], 0);
            int vslot = local_temp(co, vt);
            if (co->failed) {
                return;
            }
            emit_load(co, val_slot);
            emit_load(co, ktemp);
            /* val[key]: a mapping pattern matches a dict */
            emit_rk(co, VELO_OP_INDEX,
                    VELO_KEY_CELL_ARG(
                        VELO_INDEX_ARG(VELO_LT_DICT,
                                       velo_lang_slot_kind_of_type(vt)),
                        key_cell),
                    (velo_vm_kind_t)velo_lang_slot_kind_of_type(vt));
            emit_store(co, vslot);
            compile_pattern_test(co, vslot, pat->items.items[i + 1], fail_chain,
                                 binds);
        }
        return;
    }
    }
}

/* Push whether the `T | None` subject in local @p slot is present (@p present)
 * or absent: an `!= None` / `== None` on the cell (EQ_OPT) or, for a pointer
 * payload, on the slot (EQ_OPT_PTR). */
static void
emit_opt_presence(compiler_t *co, int slot, bool present)
{
    const velo_lang_type_t *t = cc_resolve_tvar(co->chunk->locals[slot].type);
    emit_load(co, slot);
    emit(co, VELO_OP_CONST, add_const_none(co));
    if (t->kind == VELO_LT_OPTIONAL) {
        velo_lang_type_kind_t pk =
            velo_lang_slot_kind_of_type(cc_resolve_tvar(t->elem));
        emit_widen_to(co, VELO_LT_NONE, VELO_LT_OPTIONAL);
        emit(co, VELO_OP_EQ_OPT, VELO_EQ_OPT_ARG(pk, present));
        return;
    }
    emit(co, VELO_OP_EQ_OPT_PTR,
         VELO_EQ_OPT_ARG((velo_lang_type_kind_t)local_kind(co, slot), present));
}

/* One arm's pattern test over a `T | None` subject in @p subj_slot
 * (DEC-OPT-9): `case None:` tests absence; an arm that unwraps
 * (velo_ast_pattern_unwraps) tests presence, then its pattern against the
 * payload (a cell narrowed into a temp; a pointer payload is the slot
 * itself); `_` and a capture of the whole optional test nothing. */
static void
compile_opt_arm_test(compiler_t *co, int subj_slot, const velo_ast_node_t *pat,
                     int *fail_chain, pat_binds_t *binds)
{
    bool none = velo_ast_pattern_is_none(pat);
    if (!none && !velo_ast_pattern_unwraps(pat)) {
        compile_pattern_test(co, subj_slot, pat, fail_chain, binds);
        return;
    }
    emit_opt_presence(co, subj_slot, !none);
    *fail_chain = emit(co, VELO_OP_JUMP_IF_FALSE_BOOL, *fail_chain);
    if (none) {
        return;
    }
    const velo_lang_type_t *t =
        cc_resolve_tvar(co->chunk->locals[subj_slot].type);
    int slot = subj_slot;
    if (t->kind == VELO_LT_OPTIONAL) {
        const velo_lang_type_t *pt = cc_resolve_tvar(t->elem);
        slot = local_temp(co, pt);
        if (co->failed) {
            return;
        }
        emit_load_as(co, subj_slot,
                     (velo_vm_kind_t)velo_lang_slot_kind_of_type(pt));
        emit_store(co, slot);
    }
    compile_pattern_test(co, slot, pat, fail_chain, binds);
}

/* The index of the error variant of the fallible subject type @p ut that the
 * struct pattern @p pat names, or -1 when it names none (an ok-struct arm, or
 * any other pattern). Variants are the single error struct (0) or a sum's
 * items in order. */
static int
eu_pattern_variant(const velo_lang_type_t *ut, const velo_ast_node_t *pat)
{
    if (pat == NULL || pat->aux != VELO_AST_PAT_STRUCT ||
        pat->resolved_decl == NULL) {
        return -1;
    }
    if (ut->sdecl->kind != VELO_AST_SUM_DECL) {
        return pat->resolved_decl == ut->sdecl ? 0 : -1;
    }
    for (size_t v = 0; v < ut->sdecl->items.count; v++) {
        if (ut->sdecl->items.items[v]->resolved_decl == pat->resolved_decl) {
            return (int)v;
        }
    }
    return -1;
}

/* An unguarded error arm's struct pattern @p pat takes EVERY instance of its
 * variant: each field a capture or `_` (a literal field refines it; the
 * checker's coverage rule, eu_uncovered_variant, counts at least these). */
static bool
eu_pattern_is_total(const velo_ast_node_t *pat)
{
    for (size_t i = 0; i < pat->items.count; i++) {
        int k = pat->items.items[i]->aux;
        if (k != VELO_AST_PAT_CAPTURE && k != VELO_AST_PAT_WILDCARD) {
            return false;
        }
    }
    return true;
}

/* Is @p pat an or of error variants of the fallible subject type @p ut (the
 * checker admits an or of only error variants or only ok values)? */
static bool
eu_pattern_is_error_or(const velo_lang_type_t *ut, const velo_ast_node_t *pat)
{
    if (pat == NULL || pat->aux != VELO_AST_PAT_OR || pat->items.count == 0) {
        return false;
    }
    for (size_t i = 0; i < pat->items.count; i++) {
        if (eu_pattern_variant(ut, pat->items.items[i]) < 0) {
            return false;
        }
    }
    return true;
}

/* Mark in @p *taken the variant error struct pattern @p pat names, when its
 * unguarded arm (@p guarded false) takes every instance of it. */
static void
eu_take_variant(const velo_lang_type_t *ut, const velo_ast_node_t *pat,
                bool guarded, uint64_t *taken)
{
    int variant = eu_pattern_variant(ut, pat);
    if (variant >= 0 && variant < 64 && !guarded && eu_pattern_is_total(pat)) {
        *taken |= (uint64_t)1 << variant;
    }
}

/* Jump to @p *fail_chain when the fallible subject in @p slot holds an ERROR:
 * an ok arm (a capture, `_`, a literal) tests the ok half
 * only, wherever it stands among the error arms. The escape walk's
 * escape_arm_subject_cls relies on a capture binding the ok half alone. */
static void
emit_eu_is_ok_test(compiler_t *co, int slot, const velo_lang_type_t *ut,
                   int *fail_chain)
{
    const velo_ast_node_t *err = ut->sdecl;
    size_t nvar = err->kind == VELO_AST_SUM_DECL ? err->items.count : 1;
    for (size_t v = 0; v < nvar && !co->failed; v++) {
        const velo_ast_node_t *sdecl = err->kind == VELO_AST_SUM_DECL
                                           ? err->items.items[v]->resolved_decl
                                           : err;
        if (sdecl == NULL) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, err,
                    "an error variant has no recorded struct");
            return;
        }
        int di = add_sdecl(co, sdecl);
        if (co->failed) {
            return;
        }
        emit_load(co, slot);
        emit(co, VELO_OP_MATCH_TYPE,
             VELO_MATCH_TYPE_ARG(di, kind_is_cell(local_kind(co, slot))));
        int not_this = emit(co, VELO_OP_JUMP_IF_FALSE_BOOL, 0);
        *fail_chain = emit(co, VELO_OP_JUMP, *fail_chain);
        patch_jump(co, not_this);
    }
}

/* The channel the instruction just emitted RECEIVED (a CHAN_RECV, or a
 * CHAN_FOR_NEXT when @p rhs is NULL, of a channel element) or MINTED (a
 * MAKE_CHAN, with its CHAN_RX_OWNER) is about to be stored in the name
 * (@p nm, @p nl): when the plan admits the name, its hold (a hidden int
 * local per name) takes the channel and releases the one the name held
 * before (CHAN_REBIND). A binding's @p rhs must BE the recv or `Chan()`
 * call: a value reaching the store by another path (a conditional's other
 * arm) was not adopted or minted by it. */
static void
emit_chan_rebind(compiler_t *co, const char *nm, uint32_t nl,
                 const velo_ast_node_t *rhs)
{
    const velo_chunk_t *ch = co->chunk;
    if (co->failed || ch->count == 0 ||
        !velo_lang_chan_binding_releases(co->task_decl, nm, nl)) {
        return;
    }
    if (rhs != NULL) {
        if (rhs->kind != VELO_AST_CALL || rhs->a == NULL ||
            rhs->a->kind != VELO_AST_IDENT) {
            return;
        }
        const velo_instr_t *last = &ch->code[ch->count - 1];
        bool received = name_is(rhs->a, "recv") &&
                        last->op == VELO_OP_CHAN_RECV &&
                        VELO_CONTAINER_KIND(last->arg) == VELO_LT_CHAN;
        bool minted =
            name_is(rhs->a, "Chan") && (last->op == VELO_OP_MAKE_CHAN ||
                                        last->op == VELO_OP_CHAN_RX_OWNER);
        if (!received && !minted) {
            return;
        }
    }
    int slot = -1;
    for (size_t i = 0; i < co->nchan_holds; i++) {
        if (co->chan_holds[i].len == nl &&
            memcmp(co->chan_holds[i].name, nm, nl) == 0) {
            slot = co->chan_holds[i].slot;
        }
    }
    if (slot < 0) {
        if (co->nchan_holds == VELO_LANG_CHAN_HOLDS_MAX) {
            return; /* past the table: the pool keeps the hold */
        }
        slot = local_temp_kind(co, (velo_vm_kind_t)VELO_LT_INT);
        if (co->failed) {
            return;
        }
        co->chan_holds[co->nchan_holds].name = nm;
        co->chan_holds[co->nchan_holds].len = nl;
        co->chan_holds[co->nchan_holds].slot = slot;
        co->nchan_holds++;
    }
    emit(co, VELO_OP_CHAN_REBIND, slot);
}

/* `match <subject>:` — evaluate the subject into a hidden local, then for each
 * arm test its pattern (jumping to the next arm on a mismatch) and, on a match,
 * evaluate the optional guard and run the body, jumping past the rest. No match
 * falls through. */
static void
compile_match(compiler_t *co, const velo_ast_node_t *node)
{
    compile_head(co, node->a);
    int subj_slot = local_temp(co, node->a->rtype);
    if (co->failed) {
        return;
    }
    emit_widen_to(co, pushed_value_kind(node->a), local_kind(co, subj_slot));
    emit_store(co, subj_slot);
    const velo_lang_type_t *subj_t = cc_resolve_tvar(node->a->rtype);
    bool subj_opt = subj_t != NULL &&
                    (subj_t->kind == VELO_LT_OPTIONAL || subj_t->nullable);
    bool subj_eu = subj_t != NULL && subj_t->kind == VELO_LT_ERRUNION &&
                   subj_t->sdecl != NULL;
    /* The error variants an earlier total arm has taken, as a bit set; past
     * 64 variants the ok test is always emitted. */
    uint64_t taken = 0;
    size_t nvar = !subj_eu ? 0
                  : subj_t->sdecl->kind == VELO_AST_SUM_DECL
                      ? subj_t->sdecl->items.count
                      : 1;
    int end_chain = -1;
    for (size_t i = 0; i < node->items.count && !co->failed; i++) {
        const velo_ast_node_t *arm = node->items.items[i]; /* MATCH_CASE */
        int next_chain = -1;
        pat_binds_t binds = {0};
        if (subj_eu) {
            if (eu_pattern_is_error_or(subj_t, arm->a)) {
                for (size_t k = 0; k < arm->a->items.count; k++) {
                    eu_take_variant(subj_t, arm->a->items.items[k],
                                    arm->b != NULL, &taken);
                }
            } else if (eu_pattern_variant(subj_t, arm->a) >= 0) {
                eu_take_variant(subj_t, arm->a, arm->b != NULL, &taken);
            } else if (arm->a->aux != VELO_AST_PAT_STRUCT &&
                       (nvar > 64 ||
                        taken != (nvar == 64 ? ~(uint64_t)0
                                             : ((uint64_t)1 << nvar) - 1))) {
                emit_eu_is_ok_test(co, subj_slot, subj_t, &next_chain);
            }
        }
        if (subj_opt) {
            compile_opt_arm_test(co, subj_slot, arm->a, &next_chain, &binds);
        } else {
            compile_pattern_test(co, subj_slot, arm->a, &next_chain, &binds);
        }
        /* matched: bind, then the guard reads the names */
        pat_binds_flush(co, &binds);
        free(binds.items);
        if (arm->b != NULL) { /* guard: a falsy guard skips to the next arm */
            compile_head(co, arm->b);
            int jf = emit_jump_if_false(co, next_chain);
            next_chain = jf;
        }
        compile_block(co, arm->c);
        int je = emit(co, VELO_OP_JUMP, end_chain);
        end_chain = je;
        patch_break_chain(co, next_chain); /* the next arm starts here */
    }
    if (co->checked && velo_ast_match_is_total(node)) {
        /* The last arm's failed test lands here, and the checker proved it
         * cannot (vm_ops_control.spec's UNREACHABLE): a loud fault, and the
         * terminal that keeps this dead edge -- where a diverging arm's
         * rebinding would still hold its pre-match kind -- out of the kind
         * walk's join after the match. */
        emit(co, VELO_OP_UNREACHABLE, 0);
    }
    patch_break_chain(co, end_chain);
}

/* The STATIC kind of the value an element-assignment @p node (`x[i] = v` or
 * `x[i] op= v`) leaves for its store opcode: the rhs as
 * compile_expr pushed it, or compile_augassign_op's result -- float when
 * either side is float (the int side was widened), else an int (a bool side
 * went through B2I). An Array store reads its payload field by this kind,
 * never by the value's tag (velo_lang_array_set). */
static velo_lang_type_kind_t
store_value_kind(const velo_ast_node_t *node)
{
    if (velo_token_is_augassign(node->op)) {
        return node_is_float(node->a) || node_is_float(node->b) ? VELO_LT_FLOAT
                                                                : VELO_LT_INT;
    }
    return pushed_value_kind(node->b);
}

/* Emit the typed augmented operation for an augmented assignment whose target
 * VALUE is already on top of the stack (the caller loaded it via
 * GET_FIELD/INDEX/LOAD). @p node->a is the target (its recorded rtype IS the
 * loaded value's type: a field / element / variable type), @p node->b the rhs,
 * @p node->op an augmented-assignment operator. Mirrors compile_binary's
 * typed-opcode selection (int/float/mixed/bool, plus str `+`) so an int `+=`
 * runs ADD_INT, a float `+=` runs ADD_FLOAT, etc. — tag-free, instead of the
 * generic OP_ADD/OP_SUB path that dispatched on the runtime tag (now
 * handler-less). The target value sits on top (any struct/list+index it belongs
 * to stays below, untouched by the B2I/I2F conversions and the two-operand op).
 *
 * Driven by the type the checker recorded on node->a: a variable (IDENT), a
 * struct field (ATTR), and a list/dict ELEMENT target (INDEX) all carry their
 * type now (check_assign_target records the element/value type on the INDEX
 * node), so `xs[i] += v` de-boxes to the typed int/float op like the others. An
 * untyped target has no typed op and is a compile error — there is no generic
 * tag-dispatched fallback (and the recording checker rejects an any/var-typed
 * augmented-assignment target anyway). */
static void
compile_augassign_op(compiler_t *co, const velo_ast_node_t *node)
{
    velo_token_kind_t binop = velo_token_augassign_binop(node->op);
    const velo_ast_node_t *a =
        node->a; /* target value (already on the stack) */
    const velo_ast_node_t *b = node->b; /* right-hand side */
    bool a_bool = node_is_bool(a);
    bool b_bool = node_is_bool(b);
    bool a_flt = node_is_float(a);
    bool b_flt = node_is_float(b);
    bool a_intlike = node_is_int(a) || a_bool;
    bool b_intlike = node_is_int(b) || b_bool;
    int fop = binop_float_typed(binop);
    /* A mixed int-like/float pair widens the int side. The reachable case is
     * `float += int` (widen the rhs); `int += float` (the I2F-on-target arm)
     * is refused by the checker (aug_sum_narrows: the sum must fit its
     * slot). A bool target reaches the B2I arm only under `&= |= ^=` with a
     * bool value, and emit_int_to_bool stores the result back as a bool. */
    bool mixed = fop >= 0 && ((a_intlike && b_flt) || (a_flt && b_intlike));
    if (a_bool) {
        emit(co, VELO_OP_B2I, 0); /* convert the target value in place */
    }
    if (mixed && a_intlike) {
        emit(co, VELO_OP_I2F, 0);
    }
    compile_expr(co, b);
    if (b_bool) {
        emit(co, VELO_OP_B2I, 0);
    }
    if (mixed && b_intlike) {
        emit(co, VELO_OP_I2F, 0);
    }
    int typed = -1;
    if (a_intlike && b_intlike) {
        typed = binop_int_typed(binop);
    } else if ((a_flt && b_flt) || mixed) {
        typed = fop;
    } else if (binop == VELO_TOK_PLUS && node_is_string(a) &&
               node_is_string(b)) {
        /* Unreachable: the checker desugars `s += "x"` to `s = s + "x"`, and
         * refuses one on any other target. Kept for symmetry with
         * compile_binary. */
        typed = VELO_OP_CONCAT_STR;
    }
    if (typed < 0) {
        /* No typed opcode for the target/value — unreachable for a typechecked
         * program (the augmented-assign rule requires numeric operands), so
         * this is an un-typechecked compile. No generic fallback anymore. */
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "augmented assignment has no typed opcode: an operand has no "
                "recorded static type (type-check before compiling)");
        return;
    }
    emit(co, (velo_opcode_t)typed, 0);
    if (a_bool && b_bool && velo_token_is_bool_bitop(binop)) {
        emit_int_to_bool(co); /* `b &= c` on two bools stores a bool */
    }
}

/* THE TWO CLASSIFIERS ADMIT THE SAME SET, and the rule is the whole reason
 * both exist: admit the same set or the observable INTERLEAVING differs per
 * backend, which no result value would show. Read them side by side --
 * the native twin is escape.c's velo_lang_iter_lazy_pull_lowered (read by
 * native_gen_lazy_callee), down to the `!` unwrap; the
 * generic-receiver test below is a dead belt (a generic struct with methods
 * is cloned per instantiation, so a receiver's sdecl is never generic).
 *
 * The equality was DELIBERATELY FALSE between slice 2a and slice 2b: this
 * side unwrapped the `!` and pulled a fallible generator lazily while the
 * native one did not, and what kept that from being a divergence was
 * task_is_native's WHOLESALE DECLINE of a fallible generator rather than any
 * agreement here. Slice 2b gave the native step protocol its failure outcome,
 * removed that decline and the belt with it, and the equality holds again. */
static int
for_iter_gen_fn(compiler_t *co, const velo_ast_node_t *iter,
                const velo_ast_node_t **out_call)
{
    /* LOOK THROUGH THE `!`, and hand the unwrapped CALL back so there is
     * exactly ONE copy of this test. A fallible pull site is spelled
     * `for x in gen()!`, so the iterable is a TRYPROP wrapping the call --
     * without the unwrap the kind test below returns -1 and the site falls
     * back to the eager collect driver (slice 1's behaviour).
     *
     * THE OUT-PARAMETER IS THE POINT. The caller needs the same unwrapped node
     * (to bind arguments) AND needs to know whether it unwrapped (to decide
     * whether to emit the propagate block). Re-deriving either from node->b
     * puts a second copy of the test in another function, and the two
     * disagreeing is not a diagnostic but a SEGFAULT: the FAILED edge leaves
     * an extra value with nothing emitted to consume it. */
    if (iter != NULL && iter->kind == VELO_AST_TRYPROP) {
        iter = iter->a;
    }
    if (out_call != NULL) {
        *out_call = iter;
    }
    if (iter == NULL || iter->kind != VELO_AST_CALL || iter->a == NULL) {
        return -1;
    }
    const velo_ast_node_t *callee = iter->a;
    int fn = -1;
    bool is_method = false;
    /* FLAT calls (`g(...)`, unshadowed) — the CALL arm's resolution order,
     * shadowing test included. */
    if (callee->kind == VELO_AST_IDENT &&
        local_get(co, callee->text, callee->text_len) < 0) {
        fn = TASK_FN(co, iter, fn_lookup(co, callee->text, callee->text_len));
    }
    /* MODULE-DOTTED (`m.g(...)`): the same task written with a qualifier, so
     * it resolves through the module-aware resolver the ordinary dotted CALL
     * arm uses (module_fn_lookup, which honours an `import X as m` alias) —
     * never a name scan, which would ignore both the alias and the module
     * filter. Checked before the method arm, whose receiver test would
     * otherwise read a MODULE name as a value. */
    if (fn < 0 && callee->kind == VELO_AST_ATTR &&
        callee->aux == VELO_AST_ATTR_MODULE_MEMBER && callee->a != NULL &&
        callee->a->kind == VELO_AST_IDENT) {
        fn = TASK_FN(co, iter,
                     module_fn_lookup(co, callee->a->text, callee->a->text_len,
                                      callee->text, callee->text_len));
    }
    /* METHOD form (`for v in obj.m(args)`): lazy ONLY when the receiver's
     * STATIC type is a concrete, NON-GENERIC struct — the method then
     * resolves at COMPILE time and the site reuses plain GEN_MAKE with self
     * as argument 0. A protocol receiver dispatches at runtime (its
     * implementors may even mix generator and plain methods behind one
     * List[T] signature) and a generic receiver monomorphizes elsewhere —
     * both stay eager on both backends (a sum receiver is checker-rejected
     * outright). */
    if (fn < 0 && callee->kind == VELO_AST_ATTR &&
        callee->aux != VELO_AST_ATTR_MODULE_MEMBER && callee->a != NULL &&
        callee->a->rtype != NULL && callee->a->rtype->kind == VELO_LT_STRUCT &&
        callee->a->rtype->sdecl != NULL) {
        const velo_ast_node_t *sdecl = callee->a->rtype->sdecl;
        if (!velo_ast_decl_is_generic(sdecl)) {
            for (size_t i = 0; i < co->nfns; i++) {
                if (co->fns[i].method_of == sdecl &&
                    co->fns[i].name_len == callee->text_len &&
                    memcmp(co->fns[i].name, callee->text, callee->text_len) ==
                        0) {
                    fn = (int)i;
                    is_method = true;
                    break;
                }
            }
        }
    }
    if (fn < 0 || co->fns[fn].decl == NULL || !co->fns[fn].decl->is_generator ||
        co->fns[fn].decl->b == NULL) {
        return -1;
    }
    /* A FALLIBLE generator DOES lazy-bind since slice 2: its failure travels
     * the loop's ordinary exit edge and the compiler emits a propagate block
     * at that target. Slice 1's belt here (route to the collect driver) is
     * DELETED rather than inverted, so there is one path and not two. */
    if (velo_ast_decl_is_generic(co->fns[fn].decl)) {
        /* The generic TEMPLATE itself. In practice unreachable: a call site
         * resolves to the MONOMORPHIZED clone (empty tparam list), which
         * passes and pulls lazily — generic generators ARE lazy, per
         * instantiation, on both backends (the native gate has the same
         * belt). Kept as a belt against a resolution change. */
        return -1;
    }
    /* The call must BIND to the callee's parameters — positionally, by
     * keyword, or from a default; the GEN_MAKE site pushes the bound list
     * through the same compile_bound_args an ordinary call uses. A
     * `*args`/`**kwargs` callee stays EAGER, matching the native gate: the
     * emitted step struct holds one member per declared parameter, and that
     * shape emitted uncompilable C at HEAD. */
    {
        velo_bind_result_t res;
        char errbuf[128];
        const velo_ast_node_t *at = NULL;
        size_t self_off = is_method ? 1u : 0u;
        if (co->fns[fn].decl->items.count < self_off ||
            velo_ast_bind_call(iter, co->fns[fn].decl, self_off,
                               VELO_LANG_MAX_ARGS, &res, errbuf, sizeof errbuf,
                               &at) < 0 ||
            res.vararg_param != NULL || res.kwargs_param != NULL) {
            return -1;
        }
    }
    int slot = cc_resolve_call_slot(co->fns[fn].decl, iter);
    return slot >= 0 ? slot : fn;
}

/* Compile a statement HEAD (an `if` / `while` condition, a `for` iterable,
 * a `match` scrutinee or guard, a `with` deadline, a `select` arm's
 * operand, a `select` timeout) under the position its plan row blames — the
 * statement's (corollary 1 of the position rule), so the cursor does not
 * move, except for a timeout, whose row blames its `timeout` arm;
 * a plan
 * that blamed the head itself would move it, on this backend exactly as on
 * native (lower_native_head_cond). Restored afterwards. */
static void
compile_head(compiler_t *co, const velo_ast_node_t *head)
{
    const velo_lang_fault_site_t *s = plan_site(co, head);
    if (s == NULL) {
        return;
    }
    uint32_t saved_line = co->cur_line;
    uint32_t saved_col = co->cur_col;
    if (s->blame != NULL) {
        co->cur_line = s->blame->line;
        co->cur_col = s->blame->col;
    }
    compile_expr(co, head);
    co->cur_line = saved_line;
    co->cur_col = saved_col;
}

/* The gen plan's S1 recorder (gen_plan.h; Debug builds, a test's sink
 * only): GEN_YIELD @p pc for YIELD @p node, with this chunk's emission
 * ordinal and the loops open here, outermost first. */
static void
gen_rec_point(const compiler_t *co, const velo_ast_node_t *node, int pc)
{
    const velo_ast_node_t *loops[sizeof co->loops / sizeof co->loops[0]];
    uint32_t n = 0;
    for (int i = 0;
         i < co->n_loops && (size_t)i < sizeof loops / sizeof loops[0]; i++) {
        loops[n++] = co->loops[i].node;
    }
    velo_lang_gen_rec_event_t ev = {
        .kind = VELO_LANG_GEN_REC_POINT,
        .backend = VELO_LANG_GEN_REC_VM,
        .decl = co->task_decl,
        .node = node,
        .ordinal = co->gen_yields,
        .pc = pc,
        .loops = loops,
        .nloops = n,
        .slot = -1,
    };
    velo_lang_gen_rec_note(&ev);
}

static void compile_stmt_core(compiler_t *co, const velo_ast_node_t *node);

/* THE ONE PLACE a source position is stamped onto emitted bytecode (T2b).
 *
 * Every instruction `emit`ted while this statement is being compiled inherits
 * its line and column, and the SAVE/RESTORE is what makes that true of the
 * enclosing statement again afterwards: without it a nested block's last
 * statement would keep stamping the loop epilogue and the fault positions would
 * drift a few lines down the file.
 *
 * A node with no position (a desugar's synthesized statement) leaves the
 * enclosing statement's position in force rather than clearing it — the
 * enclosing line is where the programmer wrote the construct that produced it.
 */

void
compile_stmt(compiler_t *co, const velo_ast_node_t *node)
{
    uint32_t saved_line = co->cur_line;
    uint32_t saved_col = co->cur_col;
    uint16_t saved_pos_mod = co->pos_mod;
    /* THE POSITION every instruction of this statement is stamped with is
     * the fault plan's: its own start, or — a synthesized
     * statement with no position — the statement the source shows. */
    const velo_lang_fault_site_t *site = plan_site(co, node);
    if (site == NULL) {
        return;
    }
    if (site->blame != NULL) {
        co->cur_line = site->blame->line;
        co->cur_col = site->blame->col;
        co->pos_mod = co->cur_mod;
    }
    /* S0 recorder: an escaping statement keys its own edge; any other keys
     * none, so a defer emission it holds is noted under no escape. */
    bool escapes =
        node->kind == VELO_AST_RETURN || node->kind == VELO_AST_FAIL ||
        node->kind == VELO_AST_BREAK || node->kind == VELO_AST_CONTINUE;
    const velo_ast_node_t *saved_rec =
        exit_rec_enter(co, escapes ? node : NULL);
    /* The fault head in force under this statement (fault_note). */
    int32_t saved_fault = co->fault_cur;
    if (co->cplan != NULL && !co->fault_forced) {
        co->fault_cur = velo_lang_cancel_plan_ob_of(co->cplan, site->armed);
    }
    fault_note(co, co->fault_cur);
    compile_stmt_core(co, node);
    co->fault_cur = saved_fault;
    if (node->kind == VELO_AST_DEFER && co->cplan != NULL && co->fault_forced) {
        /* A defer armed INSIDE an exit-edge defer body heads every later
         * statement of its block: a fault there runs it (a `with <file>`
         * close) before what the body's edge still owes. compile_block
         * ends the window. */
        int32_t ob = velo_lang_cancel_plan_ob_of(co->cplan, node);
        if (ob >= 0) {
            co->fault_cur = ob;
        }
    }
    fault_note(co, co->fault_cur);
    co->exit_rec_key = saved_rec;
    co->cur_line = saved_line;
    co->cur_col = saved_col;
    co->pos_mod = saved_pos_mod;
}

/* True if @p n is a call the checker stamped as the builtin `fault`. */
static bool
call_is_builtin_fault(const velo_ast_node_t *n)
{
    return n->kind == VELO_AST_CALL && n->a != NULL &&
           n->a->kind == VELO_AST_IDENT &&
           n->aux == (int32_t)VELO_AST_CALL_BUILTIN_FAULT;
}

static void
compile_stmt_core(compiler_t *co, const velo_ast_node_t *node)
{
    switch (node->kind) {
    case VELO_AST_BLOCK:
        /* A nested statement block (e.g. the `with … as f:` desugar); locals
         * are function-scoped, so this just runs the statements in order. */
        compile_block(co, node);
        return;
    case VELO_AST_LET: {
        if (node->b != NULL) {
            /* `mut d = a * b + c` — try the fused-chain compile first (the
             * VM's twin of codegen_stmt_fuse.c's automatic elementwise fusion);
             * it compiles the ordinary way itself when the chain does not
             * qualify. */
            if (!compile_fused_bind(co, node->b)) {
                compile_expr(co, node->b);
            }
        } else {
            /* A value-less declaration `mut x: T`: the slot's ZERO by its
             * kind -- 0 / 0.0 / False for a scalar, None
             * (the zero slot every pointer kind loads as None, slot.h) for
             * the rest -- so the slot holds what its kind admits before the
             * first assignment the checker requires on every path (a None
             * tag in an int slot was the one store no row admitted). The
             * STORE also keeps the row's pc past 0 (a parameter's category)
             * and resets a loop-body declaration each pass, as before. */
            velo_lang_type_kind_t zk = node_type_kind(node->a);
            if (zk == VELO_LT_INT || zk == VELO_LT_ENUM || zk == VELO_LT_CHAR) {
                emit(co, VELO_OP_CONST, add_const_int(co, 0));
            } else if (zk == VELO_LT_FLOAT) {
                emit(co, VELO_OP_CONST,
                     add_const(co, velo_lang_float(0.0), VELO_LT_FLOAT));
            } else if (zk == VELO_LT_BOOL) {
                emit(co, VELO_OP_CONST, add_const_bool(co, false));
            } else {
                emit(co, VELO_OP_CONST, add_const_none(co));
                /* A cell row's zero is the None PAIR. */
                emit_widen_to(co, VELO_LT_NONE, (velo_vm_kind_t)zk);
            }
        }
        if (co->failed) {
            return;
        }
        if (node->b != NULL) {
            emit_chan_rebind(co, node->text, node->text_len, node->b);
        }
        /* An annotated `x: T = e` is typed by its ANNOTATION, which
         * ty_from_annotation stamps with the resolved type; an unannotated
         * `mut x = e` takes the initializer's. Reading the annotation FIRST
         * is what makes `x: float = 3` a float rather than the int the
         * initializer records — the same order codegen's native_local_type
         * uses, and the one place the two could have disagreed. */
        int slot = local_define(co, node->text, node->text_len,
                                node->a != NULL   ? node->a->rtype
                                : node->b != NULL ? node->b->rtype
                                                  : NULL);
        /* Into the ROW's kind: `s: Shape = Circle(...)` wraps
         * the variant; a value-less declaration's zero is already the row's
         * width. */
        if (node->b != NULL) {
            emit_widen_to(co, pushed_value_kind(node->b), local_kind(co, slot));
        }
        emit_store(co, slot);
        return;
    }
    case VELO_AST_ASSIGN: {
        /* Struct field assignment `base.field [op]= v` (SET_FIELD mutates in
         * place; the checker resolved the field to the ATTR's aux). The base is
         * compiled once; an augmented op DUPs the struct so the read and the
         * write share one evaluation (base evaluated
         * once), even for a side-effecting base. */
        if (node->a->kind == VELO_AST_ATTR) {
            const velo_ast_node_t *attr = node->a;
            if (attr->aux < 0) {
                co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                        "field assignment requires a struct");
                return;
            }
            const velo_ast_node_t *sroot = NULL;
            int cow =
                cow_root_slot(co, attr->a, &sroot); /* CoW before mutating */
            if (cow >= 0) {
                emit_cow_local(co, cow, sroot);
            }
            compile_expr(co, attr->a); /* struct (write target, stays below) */
            if (velo_token_is_augassign(node->op)) {
                emit(co, VELO_OP_DUP, 0); /* struct (to read from) */
                emit(co, VELO_OP_GET_FIELD,
                     field_arg(co, attr, attr->aux, attr->rtype));
                compile_augassign_op(co, node); /* field value on top */
            } else {
                compile_expr(co, node->b);
                /* into the FIELD's kind */
                emit_widen_to(co, pushed_value_kind(node->b),
                              type_slot_kind(attr->rtype));
            }
            if (!co->failed) {
                /* Privatise a foreign value by its static TYPE (recorded on the
                 * ATTR target), via a print_types offset. */
                int off = store_print_type(co, attr->rtype, false);
                if (off >= 0) {
                    emit(co, VELO_OP_COW_VALUE, off);
                }
                if (velo_lang_exit_plan_store_keep(co->xplan, node) ==
                        VELO_LANG_KEEP_STR &&
                    !velo_lang_exit_plan_value_placed(co->xplan, node->b)) {
                    emit(co, VELO_OP_LL_COPY,
                         VELO_LL_ARG(0, ll_dest_arg(co, node))); /* the str */
                }
                emit(co, VELO_OP_SET_FIELD,
                     field_arg(co, attr, attr->aux, attr->rtype));
            }
            return;
        }
        /* List element assignment `xs[i] [op]= v` (SET_INDEX mutates in place).
         * The list + index are compiled once; an augmented op DUP2s them so the
         * read and the write share one evaluation, like the struct-field path.
         */
        if (node->a->kind == VELO_AST_INDEX &&
            (node_type_kind(node->a->a) == VELO_LT_SHARED_DICT ||
             node_type_kind(node->a->a) == VELO_LT_SHARED_LIST)) {
            cc_shared_assign(co, node); /* a handle: no copy-on-write */
            return;
        }
        if (node->a->kind == VELO_AST_INDEX) {
            const velo_ast_node_t *ix = node->a;
            const velo_ast_node_t *lroot = NULL;
            int cow =
                cow_root_slot(co, ix->a, &lroot); /* CoW before mutating */
            if (cow >= 0) {
                emit_cow_local(co, cow, lroot);
            }
            compile_expr(co, ix->a); /* list  */
            /* `t[i, j] [op]= v` — the multi-index twin of the read arm. The
             * array and every index are compiled ONCE, and the augmented form
             * reads through them with TENSOR_INDEX_PEEK rather than re-pushing
             * — DUP2 cannot serve, because it copies exactly two slots and a
             * rank-n target is `nix + 1`. Re-pushing was the first version and
             * it was a silent divergence: the C backend spills the multi-index
             * into one temp array and evaluates it once, so
             * `t[bump(1), 0] += 3` printed "bump" twice on the VM and once
             * natively (review, MEASURED). */
            if (ix->items.count > 0) {
                size_t nix = 1 + ix->items.count;
                for (size_t i = 0; i < nix && !co->failed; i++) {
                    compile_tensor_int(co,
                                       i == 0 ? ix->b : ix->items.items[i - 1]);
                }
                if (velo_token_is_augassign(node->op)) {
                    emit_rk(co, VELO_OP_TENSOR_INDEX_PEEK, (int32_t)nix,
                            node_slot_kind(ix));
                    compile_augassign_op(co, node);
                } else {
                    compile_expr(co, node->b);
                }
                if (!co->failed) {
                    emit(co, VELO_OP_TENSOR_INDEX_SET,
                         VELO_STORE_ARG(nix, store_value_kind(node)));
                }
                return;
            }
            /* index; a `T | None` key is a two-slot cell */
            bool key_cell = node_type_kind(ix->a) == VELO_LT_DICT
                                ? compile_key_operand(co, ix->b, ix->a)
                                : (compile_expr(co, ix->b), false);
            bool ll = velo_lang_exit_plan_store_long_lived(co->xplan, node);
            if (ll && node_type_kind(ix->b) == VELO_LT_STRING) {
                emit(co, VELO_OP_LL_COPY,
                     VELO_LL_ARG(1, ll_dest_arg(co, node))); /* a new key */
            }
            if (velo_token_is_augassign(node->op) && key_cell) {
                /* DUP2 copies two slots and the key is two: the dict and
                 * the key go to temps, each read twice */
                int ktemp = local_temp(
                    co, cc_resolve_tvar(cc_resolve_tvar(ix->a->rtype)->key));
                int dtemp = local_temp(co, ix->a->rtype);
                if (co->failed) {
                    return;
                }
                emit_store(co, ktemp);
                emit_store(co, dtemp);
                emit_load(co, dtemp);
                emit_load(co, ktemp);
                emit_load(co, dtemp);
                emit_load(co, ktemp);
                emit_rk(
                    co, VELO_OP_INDEX,
                    VELO_KEY_CELL_ARG(
                        VELO_INDEX_ARG(VELO_LT_DICT, node_slot_kind(ix)), true),
                    node_slot_kind(ix));
                compile_augassign_op(co, node); /* element value on top */
            } else if (velo_token_is_augassign(node->op)) {
                emit(co, VELO_OP_DUP2, 0); /* list, idx (to read from) */
                emit_rk(
                    co, VELO_OP_INDEX,
                    VELO_INDEX_ARG(node_type_kind(ix->a), node_slot_kind(ix)),
                    node_slot_kind(ix));
                compile_augassign_op(co, node); /* element value on top */
            } else {
                compile_expr(co, node->b);
                /* into the ELEMENT's kind */
                emit_widen_to(co, pushed_value_kind(node->b),
                              type_slot_kind(ix->rtype));
            }
            if (!co->failed) {
                /* Privatise a foreign value by its static TYPE (recorded on the
                 * INDEX target), via a print_types offset. */
                int off = store_print_type(co, ix->rtype, false);
                if (off >= 0) {
                    emit(co, VELO_OP_COW_VALUE, off);
                }
                if (ll && node_type_kind(ix) == VELO_LT_STRING &&
                    !velo_lang_exit_plan_value_placed(co->xplan, node->b)) {
                    emit(co, VELO_OP_LL_COPY,
                         VELO_LL_ARG(0, ll_dest_arg(co, node))); /* a str */
                }
                /* The VALUE's kind rides the arg for every base:
                 * an Array store narrows by it, a list / dict store
                 * reads the value's WIDTH off it (the element kind, as
                 * widened above). */
                velo_lang_type_kind_t bk = node_type_kind(ix->a);
                emit(co, VELO_OP_SET_INDEX,
                     VELO_KEY_CELL_ARG(
                         VELO_STORE_ARG(bk,
                                        bk == VELO_LT_ARRAY
                                            ? store_value_kind(node)
                                            : velo_lang_slot_kind_of_type(
                                                  cc_resolve_tvar(ix->rtype))),
                         key_cell));
            }
            return;
        }
        if (node->a->kind != VELO_AST_IDENT) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "only simple names can be assigned");
            return;
        }
        const velo_ast_node_t *target = node->a;
        if (velo_token_is_augassign(node->op)) {
            int slot = local_get_kind(co, target->text, target->text_len,
                                      node_slot_kind(target));
            if (slot < 0) {
                co_fail(co, VELO_ERROR_LANG_NAME, target,
                        "augmented assignment to unbound name '%.*s'",
                        (int)target->text_len, target->text);
                return;
            }
            emit_load(co, slot);
            compile_augassign_op(co, node); /* variable value on top */
            if (co->failed) {
                return;
            }
            emit_store(co, slot);
            return;
        }
        /* `d = a * b + c` (a fresh name OR a reassignment) — try the
         * fused-chain compile first, exactly as the LET arm does; it compiles
         * the ordinary way itself when the chain does not qualify. Matches
         * codegen_stmt_fuse.c's own ASSIGN arm, which tries `lower_fused_bind`
         * for every plain-`=` IDENT target regardless of whether the name is
         * fresh. */
        if (!compile_fused_bind(co, node->b)) {
            compile_expr(co, node->b);
        }
        if (co->failed) {
            return;
        }
        /* The type the name is BOUND AT by this store, for the row: the
         * checker's binding stamp on the target -- an annotated
         * local's declared type (a variant into a sum local, an int into a
         * float one), an inferred local's retype the value's own type
         * (`x = 10; x = x / 2` binds a float). A plain `h = spawn …` that
         * CREATES the binding carries no stamp (the checker stamps only a
         * target it found a symbol for), so the initializer's type, which IS
         * the inferred type there, answers -- the same fallback the `let` arm
         * makes; without it the commonest unannotated binding in the corpus
         * would land in the locals table untyped. codegen's binding_ctype
         * reads the same stamp. */
        emit_chan_rebind(co, target->text, target->text_len, node->b);
        const velo_lang_type_t *stored =
            target->rtype != NULL ? target->rtype : node->b->rtype;
        int aslot = local_define(co, target->text, target->text_len, stored);
        /* Into the ROW's kind: a variant assigned to a
         * sum-typed local wraps; a retype at an unrelated kind went to a
         * fresh row (local_define), which this store is the first write
         * of. */
        emit_widen_to(co, pushed_value_kind(node->b), local_kind(co, aslot));
        emit_store(co, aslot);
        return;
    }
    case VELO_AST_FAIL:
        /* `fail e` — the error value IS the return value (a union's runtime
         * rep is the untagged value; the VM's tags identify it): compile e,
         * run the error-exit defers, return. */
        {
            const velo_lang_exit_t *x = plan_exit(co, node);
            emit_return_gen_frees(co, x); /* retention (b) */
            if (co->failed) {
                return;
            }
            compile_expr(co, node->a);
            if (co->failed) {
                return;
            }
            /* the error value into the task's union return (two slots). A
             * GENERATOR's `fail` returns the bare error STRUCT (one slot):
             * its drivers read "a struct, or None = exhausted" off the
             * result (gen_pull's completion test, lang_eu_classify). */
            if (!co->chunk->is_generator) {
                emit_widen_to(co, pushed_value_kind(node->a),
                              type_slot_kind(co->chunk->ret_type));
            }
            emit_exit_obs(co, x, node);
            if (co->failed) {
                return;
            }
            emit_return(co);
            return;
        }
    case VELO_AST_DEFER:
        /* Arm it: a fall-through emits it from here
         * (emit_fallthrough_defers), an escape from the exit plan. */
        if (co->n_defers >= VELO_LANG_MAX_DEFERS) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "too many defer blocks in one task");
            return;
        }
        co->defers[co->n_defers] = node;
        co->n_defers++;
        return;
    case VELO_AST_YIELD:
        /* Push the value and suspend the instance; the consumer's GEN_NEXT
         * (or a collect driver) hands the latch out and resumes here on the
         * next pull. One form for every generator, methods included. */
        compile_expr(co, node->a);
        if (!co->failed) {
            /* into the yield element's kind */
            emit_widen_to(co, pushed_value_kind(node->a),
                          (velo_vm_kind_t)co->chunk->gen_elem_kind);
            int at = emit(co, VELO_OP_GEN_YIELD, 0);
            co->gen_yields++;
            note_gen_yield(co, at, node);
            if (VELO_LANG_GEN_REC_ON()) {
                gen_rec_point(co, node, at);
            }
        }
        return;
    case VELO_AST_RETURN: {
        const velo_lang_exit_t *x = plan_exit(co, node);
        emit_return_gen_frees(co, x); /* retention (b) */
        if (co->failed) {
            return;
        }
        if (node->a != NULL) {
            compile_expr(co, node->a);
            /* into the task's return kind: a bare ok value
             * into `T ! E`, a variant into a sum */
            if (!co->chunk->is_generator) {
                emit_widen_to(co, pushed_value_kind(node->a),
                              type_slot_kind(co->chunk->ret_type));
            }
        } else {
            /* A value-less return; in a generator this is EXHAUSTION (the
             * drivers read DONE as end-of-stream regardless of the value). */
            emit(co, VELO_OP_CONST, add_const_none(co));
            if (!co->chunk->is_generator) {
                emit_widen_to(co, VELO_LT_NONE,
                              type_slot_kind(co->chunk->ret_type));
            }
        }
        if (co->failed) {
            return;
        }
        emit_exit_obs(co, x, node);
        if (co->failed) {
            return;
        }
        emit_call_rewind(co);
        emit_return(co);
        return;
    }
    case VELO_AST_RAISE:
        /* A parse error since the removal; reachable only on a synthetic
         * tree. */
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "internal: 'raise' was removed (errors are values)");
        return;
    case VELO_AST_EXPR_STMT:
        compile_expr(co, node->a);
        if (!co->failed) {
            emit_pop_kind(co, pushed_value_kind(node->a));
            /* A statement `fault(msg)` never returns: end the path, so the
             * kind walk's meet at a join takes no edge through it (the
             * checker's definite assignment already treats it as diverting).
             */
            if (call_is_builtin_fault(node->a)) {
                emit(co, VELO_OP_UNREACHABLE, 0);
            }
        }
        return;
    case VELO_AST_SLEEP:
        /* Push the duration (ms) and suspend. The VM can sleep
         * anywhere — inside a loop or a called task — because the
         * whole call/operand stack is heap-resident and survives the park. */
        compile_expr(co, node->a);
        if (!co->failed) {
            emit_park(co, VELO_OP_SLEEP, 0, node, -1);
        }
        return;
    case VELO_AST_FOR: {
        /* `parallel for` is not lowered yet (slice 1 ships the
         * grammar + checker rule; the VM lowering is slice 2). The checker
         * has already accepted a well-formed one, so this is the loud decline
         * the design's slice ladder calls for, not a user-facing type error. */
        if (node->is_parallel) {
            co_fail(co, VELO_ERROR_LANG_TYPE, node,
                    "'parallel for' is not yet supported by this backend");
            return;
        }
        /* Lazy or not is the plan's verdict; this
         * compiler's own callee resolution (for_iter_gen_fn, which the
         * lowering needs for the fn index) is its witness — a plan ruling a
         * pull this compiler would lower otherwise is loud, never a
         * GEN_FREE on a level that holds no instance. */
        const velo_lang_exit_loop_t *pl = plan_loop(co, node);
        if (pl == NULL) {
            return;
        }
        const velo_ast_node_t *gcall_r = node->b;
        int gfn = node->flag || !lazy_window(co)
                      ? -1
                      : for_iter_gen_fn(co, node->b, &gcall_r);
        if (!plan_loop_agrees(co, node, pl->lazy, gfn >= 0)) {
            return;
        }
        if (gfn >= 0) {
            /* `for v in g(...)` over a generator: the LAZY pull. Bind + push
             * the args (defaults/kwargs via the same binder a call uses),
             * mint the instance, then each iteration GEN_NEXT either pushes
             * the next element or frees the instance and exits. break frees
             * eagerly (gen_on_break); continue re-enters at the GEN_NEXT. A
             * `coop for` keeps the standard path (its iterable gate never
             * admits a call), so the flag guard above is just intent. */
            velo_bind_result_t res;
            char errbuf[128];
            /* THE CALL, past a fallible pull site's `!`. Every reader in this
             * branch must use it rather than node->b: for_iter_gen_fn already
             * looks through the TRYPROP to RESOLVE the callee, and a reader
             * left on the wrapper binds arguments against the wrong node
             * ("missing argument for parameter 'n'" — measured). The same
             * unwrap-in-one-place-only shape cost slice 1 a checker bug. */
            const velo_ast_node_t *gcall = gcall_r;
            const bool gfallible = gcall != node->b;
            const velo_ast_node_t *at = gcall;
            /* The INSTANCE scope (scoped-pools-design.md
             * §2.3): mark BEFORE the receiver and arguments, so everything
             * the statement mints — args, the instance's unyielded garbage,
             * its yields and the body's temporaries — sits above the mark.
             * The slot is the level this loop is about to occupy (an
             * argument's own comprehension never marks a slot). The flag is
             * held here and stored once the level exists: compiling the
             * arguments may reuse loops[] entries above n_loops. */
            if (co->n_loops >= VELO_LANG_MAX_LOOP_DEPTH) {
                co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                        "loops nested too deep");
                return;
            }
            const int inst_li = co->n_loops;
            const bool inst = pl->instance;
            if (inst) {
                emit_scope_mark(co, inst_li);
            }
            /* Keyed on the FN TABLE, not on the callee node's kind: a
             * MODULE-DOTTED callee is an ATTR too, and reading the kind
             * would push the module NAME as self. (The native emitter did
             * spell it that way and segfaulted the moment module-dotted was
             * admitted — see cg_gen_lazy_recv.) */
            bool gmethod = co->fns[gfn].method_of != NULL;
            if (gmethod) {
                /* Method form: self is argument 0, then the written args
                 * bind against the params AFTER self. */
                compile_expr(co, gcall->a->a);
            }
            if (velo_ast_bind_call(gcall, co->fns[gfn].decl, gmethod ? 1 : 0,
                                   VELO_LANG_MAX_ARGS, &res, errbuf,
                                   sizeof errbuf, &at) < 0) {
                co_fail(co, VELO_ERROR_LANG_RUNTIME, at, "%s", errbuf);
                return;
            }
            compile_bound_args(co, &res, co->fns[gfn].decl, gmethod ? 1 : 0,
                               NULL);
            if (co->failed) {
                return;
            }
            emit(co, VELO_OP_GEN_MAKE, gfn);
            if (VELO_LANG_GEN_REC_ON()) {
                /* The gen plan's STORAGE row: a sub-VM. */
                velo_lang_gen_rec_event_t ev = {
                    .kind = VELO_LANG_GEN_REC_SITE,
                    .backend = VELO_LANG_GEN_REC_VM,
                    .decl = co->task_decl,
                    .node = node,
                    .storage = VELO_LANG_GEN_STORAGE_HEAP,
                    .pc = -1,
                    .slot = -1,
                };
                velo_lang_gen_rec_note(&ev);
            }
            /* a level a `!` edge frees keeps a copy of its
             * handle in a hidden local (the edge cannot reach the operand
             * stack's copy past the expression's own operands). */
            int gen_slot = -1;
            if (velo_lang_exit_plan_propagate_frees(co->xplan, node)) {
                gen_slot = local_temp_kind(co, VELO_VM_KIND_GEN);
                if (co->failed) {
                    return;
                }
                emit(co, VELO_OP_DUP, 0);
                emit(co, VELO_OP_STORE, gen_slot);
                if (VELO_LANG_GEN_REC_ON()) {
                    /* A hidden slot the gen plan names (GEN_SLOT). */
                    velo_lang_gen_rec_event_t ev = {
                        .kind = VELO_LANG_GEN_REC_HIDDEN,
                        .backend = VELO_LANG_GEN_REC_VM,
                        .decl = co->task_decl,
                        .node = node,
                        .pc = -1,
                        .slot = gen_slot,
                    };
                    velo_lang_gen_rec_note(&ev);
                }
            }
            /* The loop var binds the iterable's ELEMENT type, which the
             * checker stamps on the FOR node itself (there is no separate
             * node for a single loop variable — the name lives in the FOR
             * node's own text). Deriving it here from node->b instead would
             * be a second copy of a rule the checker and codegen already
             * share. */
            int var_slot =
                local_define(co, node->text, node->text_len, node->rtype);
            if (co->failed) {
                return;
            }
            int top = (int)co->chunk->count;
            int exit_iter = emit_rk(co, VELO_OP_GEN_NEXT, 0 /* patched */,
                                    node_slot_kind(node));
            emit_store(co, var_slot);
            if (co->n_loops >= VELO_LANG_MAX_LOOP_DEPTH) {
                co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                        "loops nested too deep");
                return;
            }
            int li = co->n_loops++;
            if (li != inst_li) {
                co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                        "internal: the instance scope's slot moved");
                return;
            }
            co->loops[li].continue_target = top;
            co->loops[li].break_chain = -1;
            co->loops[li].pop_on_break = 0;
            co->loops[li].range_owned = false;
            co->loops[li].gen_on_break = true;
            co->loops[li].gen_slot = gen_slot;
            co->loops[li].rewinds = false; /* a lazy pull: never (lazy-pull) */
            co->loops[li].instance = inst;
            co->loops[li].node = node;
            co->loops[li].is_coop = false; /* `coop for` never reaches this
                                              generator-pull arm — see the
                                              loops[] field's own doc. */
            compile_block(co, node->c);    /* a defer scope, like every block */
            if (co->failed) {
                return;
            }
            emit(co, VELO_OP_JUMP, top);
            patch_jump(co, exit_iter);
            patch_break_chain(co, co->loops[--co->n_loops].break_chain);
            /* The instance ends here: exhaustion (GEN_NEXT released it) and
             * a `break` of this loop (GEN_FREE released it) both land on
             * this point. */
            if (inst && !gfallible) {
                emit_carried_rewind(co, inst_li);
            }
            if (gfallible) {
                /* A FALLIBLE pull site: guard a propagate block with
                 * GEN_TRY_FAIL, which jumps only when the loop exited because
                 * the generator FAILED. Exhaustion and `break` both land here
                 * with the flag clear and fall straight through, so the normal
                 * continuation is unchanged for them.
                 *
                 * The block is the same edge sequence TRYPROP emits for an
                 * ordinary `e !`: take the error value, run the ERROR-EXIT
                 * defers, return it. GEN_NEXT left the value on the stack in
                 * the element's place, so it is stored into a slot first --
                 * the defers may park, and a slot survives that where a bare
                 * operand-stack position is harder to reason about.
                 *
                 * The failed edge skips an instance scope's rewind: the error
                 * value lives in the storage it would give back. */
                int prop =
                    emit(co, VELO_OP_GEN_JUMP_IF_FAILED, 0 /* patched */);
                if (inst) {
                    emit_carried_rewind(co, inst_li);
                }
                int after = emit(co, VELO_OP_JUMP, 0 /* patched */);
                patch_jump(co, prop);
                /* The failed pull's ERROR value: typed as the fallible call's
                 * own `T ! E` (a cell), which is what it is a half of. */
                int eslot = local_temp(co, gcall->rtype);
                if (co->failed) {
                    return;
                }
                /* GEN_NEXT's failed edge left the bare error STRUCT; the
                 * slot is the union (two slots), as the return is. */
                emit_widen_to(co, VELO_LT_STRUCT, local_kind(co, eslot));
                emit_store(co, eslot);
                emit_load(co, eslot);
                if (co->chunk->is_generator) {
                    emit(co, VELO_OP_NARROW, (int32_t)VELO_LT_STRUCT);
                }
                /* Keyed on the pull site's `!` (node->b), as the cancel
                 * plan walks it: the TRYPROP's escape joins. */
                const velo_ast_node_t *rec = exit_rec_enter(co, node->b);
                const velo_lang_exit_t *px = plan_exit(co, node->b);
                emit_propagate_gen_frees(co, px);
                emit_exit_obs(co, px, node->b);
                co->exit_rec_key = rec;
                if (co->failed) {
                    return;
                }
                emit_return(co);
                patch_jump(co, after);
            }
            return;
        }
        if (node_type_kind(node->b) == VELO_LT_CHAN) {
            /* `for msg in ch` (ITER-CHAN): the
             * channel's raw slot is UNTAGGED (chan.h) — unlike every other
             * iterable's runtime-tagged elements, a recv needs the STATIC
             * element kind (and, for a by-reference element, the full type)
             * to unpack it. That {kind, type-offset} pair already fills the
             * whole 32-bit CHAN_SEND/CHAN_RECV arg, so it cannot ALSO carry
             * FOR_ITER's own {kind, exit-jump} packing — this is two
             * instructions per pull instead: CHAN_FOR_NEXT (arg = the SAME
             * packing send()/recv() use) pushes [value, true] on a
             * delivered message or just [false] on closed-and-drained
             * (ending the loop, no fault — unlike a bare recv()), then the
             * ordinary JUMP_IF_FALSE_BOOL reads the flag and exits. Parks
             * exactly like a bare recv() (same VM_OUTCOME_CHAN_RECV /
             * future-await path), so it is covered by the identical
             * cancel-set and Domain-deadline handling — see the opcode's own
             * doc. Only ONE stack slot (the channel) persists across pulls,
             * unlike the (iterable, idx) pair below. */
            velo_lang_type_kind_t ek = chan_elem_slot_kind(node->b);
            int32_t eoff = chan_elem_type_arg(co, node->b, ek);
            compile_head(co, node->b); /* the channel; persists across pulls */
            if (co->failed) {
                return;
            }
            int var_slot =
                local_define(co, node->text, node->text_len, node->rtype);
            if (co->failed) {
                return;
            }
            begin_loop_scope(co, node);
            int top = (int)co->chunk->count;
            emit_park(co, VELO_OP_CHAN_FOR_NEXT, VELO_CONTAINER_ARG(eoff, ek),
                      node, -1);
            int exit_iter = emit_jump_if_false(co, 0 /* patched to end */);
            if (ek == VELO_LT_CHAN) {
                emit_chan_rebind(co, node->text, node->text_len, NULL);
            }
            emit_store(co, var_slot);

            if (co->n_loops >= VELO_LANG_MAX_LOOP_DEPTH) {
                co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                        "loops nested too deep");
                return;
            }
            int li = co->n_loops++;
            co->loops[li].continue_target = top;
            co->loops[li].break_chain = -1;
            co->loops[li].pop_on_break = 1; /* the persisted channel */
            co->loops[li].range_owned = false;
            co->loops[li].gen_on_break = false;
            co->loops[li].gen_slot = -1;
            co->loops[li].node = node;
            co->loops[li].is_coop = node->flag;

            compile_block(co, node->c); /* a defer scope, like every block */
            if (co->failed) {
                return;
            }
            emit_scope_rewind(co, li); /* after the body's own defers */
            if (node->flag) {
                emit_park(co, VELO_OP_COOP_TICK, 0, node->c, -1);
            }
            emit(co, VELO_OP_JUMP, top);
            patch_jump(co, exit_iter);
            patch_break_chain(co, co->loops[--co->n_loops].break_chain);
            return;
        }
        /* Lower `for v in <iter>:` to a stack-resident (list, idx) iterator
         * driven by the fused FOR_ITER:
         *     push <iter>;  push 0            ; stack: [list, idx]
         *   top: FOR_ITER end                 ; if idx<len: push elem, idx++;
         *                                     ;   else: pop the pair, goto end
         *        STORE v
         *        <body>
         *        JUMP top
         *   end:
         * One FOR_ITER per iteration replaces the old
         * LOAD/LEN/LT/JUMP_IF_FALSE/ INDEX/increment sequence; the iterator
         * lives on the operand stack, so nothing leaks if the body `return`s
         * (frame_return rewinds the stack). */
        co->loop_range = node->b;
        co->loop_range_marked = false;
        compile_head(co, node->b);
        bool range_owned = co->loop_range_marked;
        co->loop_range = NULL;
        co->loop_range_marked = false;
        int npair = VELO_FOR_ITER_SLOTS(node_type_kind(node->b));
        for (int s = 1; s < npair; s++) { /* [version,] idx */
            emit(co, VELO_OP_CONST, add_const_int(co, 0));
        }
        /* The element type the checker stamped on the FOR node — see the
         * generator arm above. */
        int var_slot =
            local_define(co, node->text, node->text_len, node->rtype);
        if (co->failed) {
            return;
        }

        begin_loop_scope(co, node); /* after the iterable: an OUTER value */
        int top = (int)co->chunk->count;
        int exit_iter =
            emit_park(co, VELO_OP_FOR_ITER, 0 /* patched to end */, node, -1);
        note_rkind(co, exit_iter, node_slot_kind(node)); /* the element */
        emit_store(co, var_slot);
        if (node->items.count == 1) {
            /* `for k, v in d` — the checker admits the pair form only over
             * a dict (a tuple-element sequence was rewritten away): read
             * the value belonging to the key just stored. */
            int val_slot = local_define(co, node->items.items[0]->text,
                                        node->items.items[0]->text_len,
                                        node->items.items[0]->rtype);
            if (co->failed) {
                return;
            }
            /* the iterable's static kind, as FOR_ITER packs it:
             * the VM checks it instead of the runtime tag */
            emit_rk(co, VELO_OP_FOR_VAL,
                    VELO_INDEX_ARG(node_type_kind(node->b),
                                   node_slot_kind(node->items.items[0])),
                    node_slot_kind(node->items.items[0]));
            emit_store(co, val_slot);
        }

        /* continue -> the FOR_ITER (advances the iterator); break must first
         * pop the iterator slots the loop leaves on the stack. */
        if (co->n_loops >= VELO_LANG_MAX_LOOP_DEPTH) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node, "loops nested too deep");
            return;
        }
        int li = co->n_loops++;
        co->loops[li].continue_target = top;
        co->loops[li].break_chain = -1;
        co->loops[li].pop_on_break = npair;
        co->loops[li].range_owned = range_owned;
        co->loops[li].gen_on_break = false;
        co->loops[li].gen_slot = -1;
        co->loops[li].node = node;
        co->loops[li].is_coop = node->flag;

        compile_block(co, node->c); /* a defer scope, like every block */
        if (co->failed) {
            return;
        }
        emit_scope_rewind(co, li); /* after the body's own defers */
        /* A cooperative loop charges a tick and may yield at each back-edge;
         * the [iterable, idx] pair is heap-resident, so resume re-runs FOR_ITER
         * at the same iteration. */
        if (node->flag) {
            emit_park(co, VELO_OP_COOP_TICK, 0, node->c, -1);
        }
        emit(co, VELO_OP_JUMP, top);
        patch_jump(co, exit_iter);
        pack_for_iter_kind(co, exit_iter, node->b,
                           node_slot_kind(node)); /* de-box D */
        patch_break_chain(co, co->loops[--co->n_loops].break_chain);
        return;
    }
    case VELO_AST_IF: {
        /* <cond>; JIF Lnext; <then>; [JUMP Lend; Lnext: <else/elif>; Lend:] */
        compile_head(co, node->a);
        if (co->failed) {
            return;
        }
        int jf = emit_jump_if_false(co, 0); /* -> Lnext */
        compile_block(co, node->b); /* a defer scope, like every block */
        if (co->failed) {
            return;
        }
        if (node->c == NULL) {
            patch_jump(co, jf); /* no else: Lnext == fall-through */
            return;
        }
        int jend = emit(co, VELO_OP_JUMP, 0); /* skip the else branch */
        patch_jump(co, jf);                   /* Lnext */
        if (node->c->kind == VELO_AST_IF) {
            compile_stmt(co, node->c); /* chained elif */
        } else {
            compile_block(co, node->c); /* else block — a defer scope */
        }
        if (co->failed) {
            return;
        }
        patch_jump(co, jend); /* Lend */
        return;
    }
    case VELO_AST_MATCH:
        compile_match(co, node);
        return;
    case VELO_AST_WHILE: {
        /* `parallel while` is not lowered yet (see the FOR arm). */
        if (node->is_parallel) {
            co_fail(co, VELO_ERROR_LANG_TYPE, node,
                    "'parallel while' is not yet supported by this backend");
            return;
        }
        /* [SCOPE_MARK d;] Ltop: <cond>; JIF Lend; <body>; [SCOPE_REWIND d;]
         * JUMP Ltop; Lend: */
        begin_loop_scope(co, node);
        int top = (int)co->chunk->count;
        /* a literal `True` condition has no value to test and
         * no fault site -- the loop leaves only through a `break` (or a
         * return/fail). Emit no test, so the bytecode has no false-edge to
         * Lend: the kind walk's definitely-written meet (vm_kinds.c) would
         * otherwise take that edge and call a name bound on every break arm
         * "not written on every path". Side effect: the loop head carries no
         * position row of its own (a debugger breakpoint on the `while True:`
         * line first fires at the back edge, after iteration 1). */
        bool always = node->a->kind == VELO_AST_BOOL && node->a->flag;
        int jf = -1;
        if (!always) {
            compile_head(co, node->a);
            if (co->failed) {
                return;
            }
            jf = emit_jump_if_false(co, 0); /* -> Lend */
        }
        /* continue -> the condition re-test; a while has no iterator pair on
         * the stack, so break discards nothing before jumping. */
        if (co->n_loops >= VELO_LANG_MAX_LOOP_DEPTH) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node, "loops nested too deep");
            return;
        }
        int li = co->n_loops++;
        co->loops[li].continue_target = top;
        co->loops[li].break_chain = -1;
        co->loops[li].pop_on_break = 0;
        co->loops[li].range_owned = false;
        co->loops[li].gen_on_break = false;
        co->loops[li].gen_slot = -1;
        co->loops[li].node = node;
        co->loops[li].is_coop = node->flag;

        compile_block(co, node->b); /* a defer scope, like every block */
        if (co->failed) {
            return;
        }
        emit_scope_rewind(co, li); /* after the body's own defers */
        /* A cooperative while charges a tick at each back-edge and may yield;
         * resume re-tests the condition (no loop-carried stack). */
        if (node->flag) {
            emit_park(co, VELO_OP_COOP_TICK, 0, node->b, -1);
        }
        emit(co, VELO_OP_JUMP, top);
        if (jf >= 0) {
            patch_jump(co, jf); /* Lend */
        }
        patch_break_chain(co, co->loops[--co->n_loops].break_chain);
        return;
    }
    case VELO_AST_CANCEL:
        /* `d.cancel()` — cooperatively terminate the block's outstanding
         * children. Same name discipline as `spawn … inside d`: valid only
         * inside the matching Domain, checked here rather than in the checker
         * because `d` is not a binding, it is a compile-time name.
         *
         * It does NOT join. The block's own DOMAIN_JOIN — or an escape's —
         * still waits for the children to settle, so `cancel` shortens the
         * WORK, never the scope. That is what keeps it composable with the
         * escape edges: `d.cancel()` then `break` cancels and then joins. */
        if (co->n_domains == 0) {
            /* Checker: typecheck_stmt.c CANCEL arm (n_domains == 0). */
            CO_CHECKER_BELT(co, VELO_ERROR_LANG_RUNTIME, node,
                            "cancel is only allowed inside a Domain block");
            return;
        }
        /* The INNERMOST open Domain — an inner block shadows an outer one, so
         * naming an enclosing Domain from inside a nested block is an unknown
         * name here rather than a silent bind to the wrong scope. */
        if (node->text_len != co->domains[co->n_domains - 1].len ||
            memcmp(node->text, co->domains[co->n_domains - 1].name,
                   node->text_len) != 0) {
            /* Checker: typecheck_stmt.c CANCEL arm (innermost-name test). */
            CO_CHECKER_BELT(co, VELO_ERROR_LANG_NAME, node,
                            "cancel refers to an unknown domain '%.*s'",
                            (int)node->text_len, node->text);
            return;
        }
        emit(co, VELO_OP_DOMAIN_CANCEL, 0);
        return;
    case VELO_AST_PASS:
        return; /* does nothing, deliberately — emit no bytecode */
    case VELO_AST_DEL:
        /* `del d[k]`: the checker admits only a Dict entry. */
        if (node->a == NULL || node->a->kind != VELO_AST_INDEX) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "internal: an unchecked 'del' target reached the VM");
            return;
        }
        if (node_type_kind(node->a->a) == VELO_LT_SHARED_DICT) {
            cc_shared_del(co, node);
            return;
        }
        compile_expr(co, node->a->a); /* the dict */
        bool key_cell = compile_key_operand(co, node->a->b, node->a->a);
        if (!co->failed) {
            emit(co, VELO_OP_DICT_DEL, VELO_KEY_CELL_ARG(0, key_cell));
        }
        return;
    case VELO_AST_BREAK:
    case VELO_AST_CONTINUE: {
        /* THE TARGET LEVEL is the exit plan's: the loop
         * the walk resolved the label to (or the innermost, unnamed), the
         * one level every backend reads — no label search of this
         * compiler's own (three backward searches would
         * have to agree). The checker guarantees a target exists, so
         * a NULL one is a backstop, loud either way; a
         * target this compiler has no open level for is a plan/lowering
         * disagreement. */
        const velo_lang_exit_t *x = plan_exit(co, node);
        if (x == NULL) {
            return;
        }
        if (x->target == NULL) {
            if (node->text == NULL) {
                co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                        "'break'/'continue' outside a loop");
            } else {
                co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                        "'%.*s' is not an enclosing loop (the type check "
                        "should have rejected this)",
                        (int)node->text_len, node->text);
            }
            return;
        }
        int li = loop_level_of(co, x->target);
        if (li < 0) {
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "internal: the exit plan's break/continue target is not "
                    "an open loop");
            return;
        }
        /* `li + 1` is the resolved target's own nesting depth (loops[] is
         * 0-based) — for an unnamed target li + 1 == co->n_loops, so this
         * generalizes the unnamed-target `co->n_loops <=
         * co->defer_emit_n_loops` check byte-identically while also covering a
         * named target whose RESOLVED level (not the current depth) lies at or
         * outside the defer body's own floor, mirroring typecheck_stmt.c's
         * `(ti + 1) <= tc->defer_loop_depth` (DEC-63-2(c)). */
        if (co->defer_emit_n_loops >= 0 && (li + 1) <= co->defer_emit_n_loops) {
            /* Leaving a defer body. The checker rejects this, so
             * it can only arrive on a compile that SKIPPED the checker — which
             * is precisely when a clean error beats the alternative, and here
             * the alternative is not a bad lowering but a SIGSEGV: emitting
             * this edge re-enters the very defer body being emitted, without
             * bound. Same posture as the `@if`/`@for` arms. */
            co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                    "'break'/'continue' inside a defer body (the type check "
                    "rejects this; emitting it would recurse without bound)");
            return;
        }
        /* THE EDGE: the exit plan's chain — the defers armed
         * since the target loop's entry, inner scopes first, NON-error, and
         * a join per `with Domain()` opened since (the same edge a `return`
         * takes, to a nearer floor; a named multi-level target reads its own
         * floor, docs/named-loops.md §5) — then the loop-structural tail.
         * The armed set is NOT popped: the loop may re-enter the body and
         * the block ends still pop normally. */
        emit_exit_obs(co, x, node);
        if (co->failed) {
            return;
        }
        emit_break_structure(co, x, node, li);
        return;
    }
    case VELO_AST_WITH: {
        /* `with Domain() as d:` lowers to OPEN, the block's statements, then
         * JOIN. The block is ordinary code: a `spawn … inside d` expression
         * (bound or bare) pushes a future, and `name = await <future>` reads it
         * (see compile_expr). `d` is tracked so those spawns validate their
         * domain name, and the blocks NEST — see the scope push below. */
        /* `with Domain(50ms)`: push the duration, and flag OPEN to pop it.
         * Compiled BEFORE the open so the deadline is absolute from the block's
         * first instant. */
        const velo_ast_node_t *deadline = velo_ast_with_deadline(node);
        if (deadline != NULL) {
            compile_head(co, deadline);
            if (co->failed) {
                return;
            }
        }
        /* `session=`: the checker rewrote the value into its int `_id` read,
         * a head like the deadline, which OPEN binds after the open. */
        const velo_ast_node_t *session = velo_ast_with_session(node);
        if (session != NULL && !session->flag) {
            CO_CHECKER_BELT(co, VELO_ERROR_LANG_RUNTIME, node,
                            "Domain(session=) needs the checker's int read");
            return;
        }
        if (session != NULL) {
            compile_head(co, session->a);
            if (co->failed) {
                return;
            }
        }
        /* The compile-time depth ceiling, matched to the VM's. The lexer's own
         * 64-level indentation cap refuses first (a block costs an indentation
         * level), so this guards the array rather than the programmer; the
         * limit a program can actually reach is the VM's, through recursion in
         * a Domain-opening helper, which has no lexical bound at all. */
        if (co->n_domains >= VELO_LANG_MAX_DOMAIN_DEPTH) {
            /* Checker: typecheck_stmt.c DOMAIN arm (tc->domains is the same
             * VELO_LANG_MAX_INDENT-sized stack, refused at the same depth). */
            CO_CHECKER_BELT(co, VELO_ERROR_LANG_RUNTIME, node,
                            "more than %d nested Domain blocks",
                            VELO_LANG_MAX_DOMAIN_DEPTH);
            return;
        }
        /* `isolate=True` (DEC-CF-1/2) is a checked LITERAL, so
         * it needs no runtime value push of its own — unlike the deadline
         * above, the compiler already knows its value (the checker copied
         * it onto `node->flag`) and packs it as a second, independent bit
         * alongside the has-deadline one (VELO_DOMAIN_ARG). */
        /* `memory=` is a checked literal too (its bytes on `ival`), pushed
         * as a constant above the deadline for OPEN to pop first. */
        bool has_memory = node->ival > 0;
        if (has_memory) {
            emit(co, VELO_OP_CONST, add_const_int(co, node->ival));
        }
        emit(co, VELO_OP_DOMAIN_OPEN,
             VELO_DOMAIN_ARG(deadline != NULL, node->flag, has_memory,
                             session != NULL));
        /* PUSH the scope. The name shadows any enclosing one for the body's
         * duration; what an escape out of it owes is the exit plan's. */
        co->domains[co->n_domains].name = node->text;
        co->domains[co->n_domains].len = node->text_len;
        co->n_domains++;
        /* THERE IS NO RESTRICTION ON WHAT A DOMAIN BODY MAY CONTAIN.
         * The list is empty. `return` / `fail` / `!` / `break` / `continue` may
         * leave the body because they do not skip the
         * block's join — every escape edge EMITS it on its way out
         * (emit_exit_obs).
         *
         * A NESTED Domain is allowed: the task carries a STACK
         * of scopes now, not one embedded nursery, and the core drain credits
         * each completion to whichever scope owns that sender. The save/restore
         * around this body is what makes the nesting work in the compiler — the
         * inner block's name shadows the outer's for the duration, so `spawn
         * f() inside d` and `d.cancel()` bind to the INNERMOST Domain, matching
         * the VM, where every DOMAIN_* opcode addresses vm_scope_top(). The
         * push/pop around it is that shadowing.
         *
         * Consequence, and it is deliberate: naming an ENCLOSING Domain from
         * inside a nested one is a compile error ("unknown domain"), because
         * the name checks read only the innermost entry. Addressing an outer
         * scope by name needs a scope INDEX on the opcodes and is its own
         * slice. A rejection, not a mislowering — the safe class. */
        if (!co->failed) {
            /* The Domain body is a DEFER SCOPE like every block (review
             * B2: both backends once agreed on the WRONG semantics —
             * defers ran at task exit — which no parity case could catch;
             * the absolute VM pin holds the order). Its defers run at the
             * body's fall-through, then its join — both the exit plan's. */
            compile_domain_body(co, node);
        }
        co->n_domains--; /* POP: the body is compiled, the scope is closed */
        return;
    }
    case VELO_AST_TRANSACTION:
        cc_shared_txn(co, node);
        return;
    case VELO_AST_SELECT: {
        /* select over futures (and one socket). Lowering (a
         * `timeout` arm is optional):
         *     <dur or 0>; SELECT_ARM            ; arm the deadline once
         *   top: LOAD f0; SELECT_TRY body0      ; first ready case wins
         *        LOAD s;  SELECT_READABLE body1 ; a `readable(s)` arm
         *        LOAD f1; SELECT_TRY body2
         *        SELECT_WAIT tmo                ; none ready: park / or -> tmo
         *                                       ; (no `timeout` arm: -> the
         *                                       ; re-poll JUMP, wait + 1)
         *        JUMP top                       ; re-poll after a wake
         *   body_i: STORE xi; <body>; JUMP end
         *   tmo: <timeout body>; JUMP end
         *   end:
         * SELECT_TRY leaves the ready future's value on the stack for the
         * body's STORE; SELECT_WAIT parks resuming at the following JUMP
         * (re-poll). */
        const velo_ast_node_t *sel = node;
        const velo_ast_node_t *timeout_arm = NULL;
        for (size_t i = 0; i < sel->items.count; i++) {
            if (sel->items.items[i]->kind == VELO_AST_TIMEOUT) {
                timeout_arm = sel->items.items[i];
            }
        }
        /* Arm the deadline: the timeout duration (0 polls), or a placeholder
         * 0 under arg 0 for a select with no timeout arm (no deadline). A
         * HEAD: its fault blames the plan's row, the `timeout` arm's own
         * line, not the `select`'s. */
        if (timeout_arm != NULL) {
            compile_head(co, timeout_arm->a);
        } else {
            emit(co, VELO_OP_CONST, add_const_int(co, 0));
        }
        emit(co, VELO_OP_SELECT_ARM, timeout_arm != NULL ? 1 : 0);
        if (co->failed) {
            return;
        }

        /* Poll loop. Collect each case's forward jump so we can patch it to the
         * case body emitted afterwards. */
        int top = (int)co->chunk->count;
        int case_jumps[VELO_LANG_MAX_SELECT_CASES];
        const velo_ast_node_t *case_arms[VELO_LANG_MAX_SELECT_CASES];
        int ncases = 0;
        for (size_t i = 0; i < sel->items.count && !co->failed; i++) {
            const velo_ast_node_t *arm = sel->items.items[i];
            if (arm->kind != VELO_AST_CASE && arm->kind != VELO_AST_READABLE &&
                arm->kind != VELO_AST_RECV_ARM) {
                continue;
            }
            if (ncases >= VELO_LANG_MAX_SELECT_CASES) {
                co_fail(co, VELO_ERROR_LANG_RUNTIME, arm,
                        "too many cases in a select");
                return;
            }
            /* Arms poll in SOURCE order, a `readable` arm among
             * the futures: the first ready one wins. A readable arm pushes
             * its handle and SELECT_READABLE[_TLS] — the checker's flag (1 =
             * TlsConn) picks which — consumes it, firing or recording the fd
             * SELECT_WAIT parks on. */
            compile_head(co, arm->a); /* the future / handle / channel */
            case_arms[ncases] = arm;
            case_jumps[ncases] =
                emit(co,
                     arm->kind == VELO_AST_CASE       ? VELO_OP_SELECT_TRY
                     : arm->kind == VELO_AST_RECV_ARM ? VELO_OP_SELECT_RECV
                     : arm->flag ? VELO_OP_SELECT_READABLE_TLS
                                 : VELO_OP_SELECT_READABLE,
                     0 /* patched */);
            if (arm->kind == VELO_AST_RECV_ARM) {
                /* the taken value's kind, and the element type an envelope
                 * copy reads (recv's own packing, carried in the row) */
                velo_lang_type_kind_t ek = chan_elem_slot_kind(arm->a);
                note_rkind_view(co, case_jumps[ncases], (velo_vm_kind_t)ek,
                                chan_elem_type_arg(co, arm->a, ek));
            }
            if (arm->kind == VELO_AST_CASE) {
                /* the winner's value: the awaited future's element; a fault
                 * view's row also names the fault value's decl */
                int32_t view = 0;
                if (arm->c != NULL) {
                    if (arm->c->named_decl == NULL) {
                        co_fail(co, VELO_ERROR_LANG_RUNTIME, arm,
                                "internal: a fault view without its checked "
                                "decl");
                        return;
                    }
                    int di = add_sdecl(co, arm->c->named_decl);
                    if (co->failed) {
                        return;
                    }
                    view = di + 1;
                }
                note_rkind_view(co, case_jumps[ncases],
                                (velo_vm_kind_t)velo_lang_slot_kind_of_type(
                                    select_case_type(arm)),
                                view);
            }
            ncases++;
        }
        if (co->failed) {
            return;
        }
        int wait_at = emit_park(co, VELO_OP_SELECT_WAIT, 0 /* patched to tmo */,
                                node, -1);
        emit(co, VELO_OP_JUMP, top); /* re-poll after a wake */

        /* Case bodies: bind the winning value, run the body, jump to end. */
        int end_jumps[VELO_LANG_MAX_SELECT_CASES + 1];
        int nend = 0;
        for (int i = 0; i < ncases && !co->failed; i++) {
            patch_jump(co, case_jumps[i]);
            const velo_ast_node_t *arm = case_arms[i];
            /* A `return` in the arm compiles through the ordinary escape
             * path — the Domain joins and defer unwinds are emitted by the
             * RETURN lowering itself (the escape-join machinery), and the
             * select leaves nothing on the stack at body entry (each
             * SELECT_TRY pops its own future; the winner's value is consumed
             * by the STORE below). The "not supported yet" fence predated
             * that machinery and was lifted jointly with the native gate's
             * (both backends admit together, as they refused together). */
            if (arm->kind == VELO_AST_CASE || arm->kind == VELO_AST_RECV_ARM) {
                /* A readable arm binds nothing (its opcode left no value).
                 * The binding's type is the awaited future's element (the
                 * checker binds the name to it but stamps no node;
                 * the compiler reads it off the future expression's type). */
                emit_store(co, local_define(co, arm->text, arm->text_len,
                                            select_case_type(arm)));
            }
            compile_block(co, arm->b); /* a defer scope, like every block */
            end_jumps[nend++] = emit(co, VELO_OP_JUMP, 0 /* patched to end */);
        }
        if (co->failed) {
            return;
        }
        /* Timeout body (SELECT_WAIT jumps here when the deadline passes).
         * WITHOUT a timeout arm SELECT_ARM armed no deadline, so the VM
         * never takes the edge: it targets the re-poll JUMP right after
         * the wait (where the park resumes anyway), not `end`. An edge to
         * `end` would claim the select can complete with no arm run, and
         * every local the arms bind would read as maybe-unwritten past it
         * in the kind walker's definitely-written analysis (the checker's
         * SELECT rule: one arm always runs). */
        if (timeout_arm == NULL) {
            co->chunk->code[wait_at].arg = wait_at + 1;
        } else {
            patch_jump(co, wait_at);
            compile_block(co, timeout_arm->b); /* a defer scope too */
            if (co->failed) {
                return;
            }
            end_jumps[nend++] = emit(co, VELO_OP_JUMP, 0);
        }
        for (int i = 0; i < nend; i++) {
            patch_jump(co, end_jumps[i]); /* all land here: end */
        }
        return;
    }
    case VELO_AST_SPAWN:
        /* A bare `spawn` is parsed as an EXPR_STMT wrapping this node, so it is
         * reached through compile_expr; a raw SPAWN statement should not occur.
         */
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "spawn is only allowed inside a Domain block");
        return;
    case VELO_AST_META_IF:
        /* Unreachable through the normal pipeline: `@if` is COMPILE-TIME, and
         * the type check folds it and splices the live arm into the enclosing
         * block, so no backend ever sees one. It can only arrive here on a
         * compile that skipped the checker — which is precisely when a clean
         * error beats walking into a node this backend has no lowering for. */
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "internal: an '@if' reached the VM unexpanded (the meta layer "
                "resolves it during the type check)");
        return;
    case VELO_AST_META_FOR:
        /* Unreachable through the normal pipeline, exactly like `@if`: `@for`
         * is COMPILE-TIME, and the type check unrolls it and splices the
         * per-field bodies into the enclosing block, so no backend ever sees
         * one. It can only arrive on a compile that skipped the checker — where
         * a clean error beats walking into a node this backend has no lowering
         * for. */
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "internal: an '@for' reached the VM unexpanded (the meta layer "
                "resolves it during the type check)");
        return;
    case VELO_AST_META_QUOTE:
        /* Unreachable through the normal pipeline, same rule as `@if`/`@for`:
         * a macro's quotation (docs/macros-design.md) is COMPILE-TIME, and
         * the type check's macro expander clones/renames/splices it away, so
         * no backend ever sees one. Reachable only on a compile that skipped
         * the checker. */
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "internal: a '@quote' reached the VM unexpanded (the macro "
                "expander resolves it during the type check)");
        return;
    default:
        co_fail(co, VELO_ERROR_LANG_RUNTIME, node,
                "this statement is not supported by the bytecode VM yet");
        return;
    }
}
