/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file compiler_emit.c
 * @brief VM compiler: declaration lookups, instruction emission, the constant
 * pools.
 *
 * The name lookups that resolve a callee to its declaration or function slot,
 * the failure and source-position stamps, emit and the park / join emitters,
 * and the constant and string-literal pools.
 */

#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/bytecode.h"
#include "velo/lang/cancel_plan.h" /* the cancel chain */
#include "velo/lang/compiler_internal.h"
#include "velo/lang/exit_plan.h"      /* every escape's obligations */
#include "velo/lang/extern_ffi.h"     /* @extern descriptor table */
#include "velo/lang/file_park_plan.h" /* the file latch's sites */
#include "velo/lang/recursion_plan.h" /* the frame budget's guard points */
#include "velo/lang/slot.h" /* velo_lang_slot_kind_of_type (container stamps), _bare_tag */
#include "velo/lang/string.h"
#include "velo/lang/type.h"

/* Resolve a callee name to a struct declaration, or NULL. Scoped to the module
 * being compiled, like fn_lookup and for the same reason: check_call tries a
 * struct constructor BEFORE the natives, so an out-of-scope `struct abs` that
 * the checker could not see would turn a native `abs(-5)` into a construction
 * here — a silently wrong answer rather than a clean disagreement.
 *
 * A checked body reads the checker's stamp wherever it writes one
 * (resolved_decl: TASK_FN and the struct PATTERN; the
 * struct CONSTRUCTOR call (CTOR_DECL), a `!`'s error-sum variants and the
 * enum member); the by-name lookups answer the program-less
 * velo_lang_compile_task, plus the fixed builtin error structs (ValueError /
 * IoError), which have one declaration program-wide. */
const velo_ast_node_t *
co_struct_lookup(const compiler_t *co, const char *name, uint32_t len)
{
    if (co->program == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < co->program->items.count; i++) {
        const velo_ast_node_t *d = co->program->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL &&
            velo_ast_reachable_as(co->program, co->cur_mod, d, name, len)) {
            return d;
        }
    }
    return NULL;
}

/* True if @p node's borrowed lexeme equals the NUL-terminated @p name. */
bool
name_is(const velo_ast_node_t *node, const char *name)
{
    size_t len = strlen(name);
    return node->text_len == len && memcmp(node->text, name, len) == 0;
}

/* Resolve a name to an enum declaration, or NULL. */
const velo_ast_node_t *
enum_decl_lookup(const compiler_t *co, const char *name, uint32_t len)
{
    if (co->program == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < co->program->items.count; i++) {
        const velo_ast_node_t *d = co->program->items.items[i];
        if (d->kind == VELO_AST_ENUM_DECL &&
            velo_ast_reachable_as(co->program, co->cur_mod, d, name, len)) {
            return d;
        }
    }
    return NULL;
}

/* Resolve a callee name to its function-table index, or -1 if not found.
 *
 * Scoped to the module being compiled (velo_ast_visible_from), which is what
 * keeps the VM's answer identical to the checker's — see compiler_t::cur_mod.
 * A single-task compile has no program to ask, and nothing to scope: there is
 * one module. */
int
fn_lookup(const compiler_t *co, const char *name, uint32_t len)
{
    for (size_t i = 0; i < co->nfns; i++) {
        if (co->fns[i].method_of != NULL) {
            continue;
        }
        /* A single-task compile has no program to scope against (and its fn may
         * carry no decl) — one module, so match by name. A multi-module compile
         * asks reachable_as, which also maps a `from X import y as z` alias
         * back to the decl (fns[i].name is the real name, not compared here).
         */
        if (co->program == NULL) {
            if (co->fns[i].name_len == len &&
                memcmp(co->fns[i].name, name, len) == 0) {
                return (int)i;
            }
        } else if (velo_ast_reachable_as(co->program, co->cur_mod,
                                         co->fns[i].decl, name, len)) {
            return (int)i;
        }
    }
    return -1;
}

/* The module id a dotted base `base` names from the current module — the module
 * brought in with `import base` (or `import X as base`; the alias is the
 * qualifier), or -1. The ONE resolver the three dotted lookups below share, so
 * an alias resolves for tasks, structs, and enums alike. */
static int
dotted_base_module(const compiler_t *co, const char *base, uint32_t blen)
{
    if (co->program == NULL) {
        return -1;
    }
    for (size_t i = 0; i < co->program->items.count; i++) {
        const velo_ast_node_t *imp = co->program->items.items[i];
        if (imp->kind != VELO_AST_IMPORT || !imp->flag ||
            imp->mod_id != co->cur_mod) {
            continue;
        }
        const char *q = NULL;
        uint32_t qlen = 0;
        velo_ast_import_qualifier(imp, &q, &qlen);
        if (qlen == blen && memcmp(q, base, blen) == 0) {
            return (int)imp->import_from;
        }
    }
    return -1;
}

/* Resolve a dotted module call `base.member` to a function index,
 * or -1. `base` names a module the current module brought in with `import base`
 * (a flagged IMPORT); `member` is a task in THAT module. Not scoped by
 * velo_ast_visible_from — a dotted member is not flat-visible; the module id is
 * the filter instead, so the answer matches the checker's module_member_sig. */
int
module_fn_lookup(const compiler_t *co, const char *base, uint32_t blen,
                 const char *member, uint32_t mlen)
{
    int from = dotted_base_module(co, base, blen);
    if (from < 0) {
        return -1;
    }
    for (size_t i = 0; i < co->nfns; i++) {
        if (co->fns[i].method_of == NULL && co->fns[i].decl != NULL &&
            co->fns[i].decl->mod_id == from && co->fns[i].name_len == mlen &&
            memcmp(co->fns[i].name, member, mlen) == 0) {
            return (int)i;
        }
    }
    return -1;
}

/* The struct a dotted constructor `base.Member(...)` names, or
 * NULL — the struct-side twin of module_fn_lookup, filtered by module id. */
const velo_ast_node_t *
module_struct_lookup(const compiler_t *co, const char *base, uint32_t blen,
                     const char *member, uint32_t mlen)
{
    int from = dotted_base_module(co, base, blen);
    if (from < 0) {
        return NULL;
    }
    for (size_t i = 0; i < co->program->items.count; i++) {
        const velo_ast_node_t *d = co->program->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL && d->mod_id == from &&
            d->text_len == mlen && memcmp(d->text, member, mlen) == 0) {
            return d;
        }
    }
    return NULL;
}

/* The fns[] slot compiled from the (non-method) TASK_DECL @p decl, or -1:
 * how a name the checker RESOLVED (resolved_decl) becomes a function index
 * without a second, by-name resolution (the
 * shadowing class; on the VM it is dormant only
 * because the checker rejects the ambiguous programs). A monomorphized
 * clone is a slot of its own (the checker retargets the call at it). */
int
fn_of_decl(const compiler_t *co, const velo_ast_node_t *decl)
{
    if (decl == NULL) {
        return -1;
    }
    for (size_t i = 0; i < co->nfns; i++) {
        if (co->fns[i].method_of == NULL && co->fns[i].decl == decl) {
            return (int)i;
        }
    }
    return -1;
}

const velo_ast_node_t *
ctor_stamp(const velo_ast_node_t *call)
{
    const velo_ast_node_t *d = call->resolved_decl;
    return call->aux == (int32_t)VELO_AST_CALL_STRUCT_CTOR && d != NULL &&
                   d->kind == VELO_AST_STRUCT_DECL
               ? d
               : NULL;
}

/* The enum a dotted member `base.Enum.MEMBER` names, or NULL —
 * the enum-side twin of module_struct_lookup, filtered by module id. */
const velo_ast_node_t *
module_enum_lookup(const compiler_t *co, const char *base, uint32_t blen,
                   const char *member, uint32_t mlen)
{
    int from = dotted_base_module(co, base, blen);
    if (from < 0) {
        return NULL;
    }
    for (size_t i = 0; i < co->program->items.count; i++) {
        const velo_ast_node_t *d = co->program->items.items[i];
        if (d->kind == VELO_AST_ENUM_DECL && d->mod_id == from &&
            d->text_len == mlen && memcmp(d->text, member, mlen) == 0) {
            return d;
        }
    }
    return NULL;
}

/* The extern-descriptor index bound to @p decl (a body-less extern task) in the
 * table @p externs[0..n), or -1 if none — matched by declaration, since a call
 * site resolves the callee decl, not its runtime slot. */
int
extern_index_of(const velo_lang_extern_desc_t *externs, size_t n,
                const velo_ast_node_t *decl)
{
    for (size_t i = 0; i < n; i++) {
        if (externs[i].decl == decl) {
            return (int)i;
        }
    }
    return -1;
}

void
co_fail(compiler_t *co, velo_error_code_t code, const velo_ast_node_t *at,
        const char *fmt, ...)
{
    if (co->failed) {
        return;
    }
    co->failed = true;
    co->error = code;
    co->err_line = at != NULL ? at->line : 0;
    co->err_col = at != NULL ? at->col : 0;
    va_list ap;
    va_start(ap, fmt);
    // NOLINTNEXTLINE(clang-analyzer-valist.Uninitialized)
    vsnprintf(co->err_msg, sizeof(co->err_msg), fmt, ap);
    va_end(ap);
}

/* The source path of module @p mod, or NULL when there is no table (a program
 * the loader never merged — an embedded caller that parsed a buffer). The
 * mod_paths table rides the PROGRAM node — the same seam a checker diagnostic
 * about an imported module reads (b2289def), and for the same reason: a merged
 * program has one AST and several sources, so a line and column alone are not
 * a location.
 *
 * MODULE 0 IS INCLUDED HERE, unlike the CHECKER's twin, and the difference is
 * deliberate. A compile-time diagnostic leaves module 0 NULL because its
 * reporter is already given the entry path; a runtime fault must agree with
 * the NATIVE backend, which has no reporter to ask and bakes every module's
 * path into the emitted unit. Filling it means both backends name the same
 * file for the same fault, which is the property the parity pins rest on. */
static const char *
co_module_path(const compiler_t *co, uint16_t mod)
{
    if (co->program == NULL || co->program->mod_paths == NULL ||
        (size_t)mod >= co->program->nmod_paths) {
        return NULL;
    }
    return co->program->mod_paths[mod];
}

/* Record the position the NEXT instruction (index @p at) starts covering, if it
 * differs from the row already in force. Appending only on a change is what
 * keeps the table one row per statement rather than one per instruction.
 *
 * A failure to grow is silently dropped: a missing position degrades the fault
 * report to the old position-less form, which is strictly better than failing a
 * compile that would otherwise have run. */
static void
record_position(compiler_t *co, size_t at)
{
    velo_chunk_t *ch = co->chunk;
    if (co->cur_line == 0) {
        return;
    }
    const char *path = co_module_path(co, co->pos_mod);
    if (ch->npositions > 0) {
        const velo_pos_entry_t *last = &ch->positions[ch->npositions - 1];
        if (last->line == co->cur_line && last->col == co->cur_col &&
            last->path == path) {
            return;
        }
    }
    /* No zero-width row is possible: this runs from `emit` alone, once per
     * instruction, and a chunk's instruction count only grows — so `at` is
     * strictly greater than the last row's. */
    if (ch->npositions == ch->positions_cap) {
        size_t newcap = ch->positions_cap == 0 ? 16 : ch->positions_cap * 2;
        velo_pos_entry_t *grown =
            realloc(ch->positions, newcap * sizeof(*grown));
        if (grown == NULL) {
            return;
        }
        ch->positions = grown;
        ch->positions_cap = newcap;
    }
    ch->positions[ch->npositions++] = (velo_pos_entry_t){
        .at = (uint32_t)at,
        .line = co->cur_line,
        .col = co->cur_col,
        .path = path,
    };
}

/* Record the spawn site of the SPAWN instruction at @p at: the callee's name
 * (@p task, @p task_len bytes, borrowed), the line its position row gives
 * (velo_chunk_position, the lookup a fault report makes) and the parameters
 * it borrows (@p borrow_mask, velo_lang_spawn_site_t). Rows ascend by `at`
 * because emission does. An OOM fails the compile like any other. */
void
note_spawn_site(compiler_t *co, int at, const char *task, uint32_t task_len,
                uint32_t borrow_mask)
{
    velo_chunk_t *ch = co->chunk;
    if (at < 0 || co->failed) {
        return;
    }
    if (ch->nspawn_sites == ch->spawn_sites_cap) {
        size_t newcap = ch->spawn_sites_cap == 0 ? 4 : ch->spawn_sites_cap * 2;
        velo_lang_spawn_site_t *grown =
            realloc(ch->spawn_sites, newcap * sizeof(*grown));
        if (grown == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return;
        }
        ch->spawn_sites = grown;
        ch->spawn_sites_cap = newcap;
    }
    assert(ch->nspawn_sites == 0 ||
           ch->spawn_sites[ch->nspawn_sites - 1].at < (uint32_t)at);
    uint32_t line = 0;
    uint32_t col = 0;
    const char *path = NULL;
    if (!velo_chunk_position(ch, (size_t)at, &line, &col, &path)) {
        line = 0;
    }
    ch->spawn_sites[ch->nspawn_sites++] = (velo_lang_spawn_site_t){
        .at = (uint32_t)at,
        .line = line,
        .task = task,
        .task_len = task_len,
        .borrow_mask = borrow_mask,
    };
}

/* Record that the instruction at @p at pushes a value of slot kind @p kind
 * (the chunk's result-kind side table, velo_rkind_entry_t):
 * for the opcodes whose pushed kind the opcode does not fix. Rows ascend by
 * `at` because emission does; asserted, since velo_chunk_rkind binary-
 * searches them. An OOM here fails the compile like any other. */
void
note_rkind(compiler_t *co, int at, velo_vm_kind_t kind)
{
    note_rkind_view(co, at, kind, 0);
}

/* @ref note_rkind with a SELECT_TRY's fault @p view (velo_rkind_entry_t). */
void
note_rkind_view(compiler_t *co, int at, velo_vm_kind_t kind, int32_t view)
{
    velo_chunk_t *ch = co->chunk;
    if (at < 0 || co->failed) {
        return;
    }
    if (ch->nrkinds == ch->rkinds_cap) {
        size_t newcap = ch->rkinds_cap == 0 ? 8 : ch->rkinds_cap * 2;
        velo_rkind_entry_t *grown =
            realloc(ch->rkinds, newcap * sizeof(*grown));
        if (grown == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return;
        }
        ch->rkinds = grown;
        ch->rkinds_cap = newcap;
    }
    assert(ch->nrkinds == 0 || ch->rkinds[ch->nrkinds - 1].at < (uint32_t)at);
    ch->rkinds[ch->nrkinds++] =
        (velo_rkind_entry_t){.at = (uint32_t)at, .kind = kind, .view = view};
}

/* The slot kind a value of @p node's recorded type rides:
 * velo_lang_slot_kind_of_type over the resolved rtype, so an `@extern`
 * handle is HANDLE (bare) and an unrecorded type ANY (a cell).
 * The one spelling for the  * result-kind rows and the typed temporaries, so
 * the two columns cannot disagree about what a type's slot holds. */
velo_vm_kind_t
node_slot_kind(const velo_ast_node_t *node)
{
    return (velo_vm_kind_t)velo_lang_slot_kind_of_type(
        cc_resolve_tvar(node != NULL ? node->rtype : NULL));
}

/* The type a `select` case arm binds: the arm's own stamp
 * when the checker recorded one, the fault view's widened union (stamped on
 * its TYPE node), else the awaited future's element type
 * (`case v = await h` binds v to Future[T]'s T, typecheck_stmt.c's CASE
 * arm). NULL (unchecked) when neither is known. */
const velo_lang_type_t *
select_case_type(const velo_ast_node_t *arm)
{
    if (arm->rtype != NULL) {
        return arm->rtype;
    }
    if (arm->c != NULL) {
        return cc_resolve_tvar(arm->c->rtype);
    }
    const velo_lang_type_t *f =
        cc_resolve_tvar(arm->a != NULL ? arm->a->rtype : NULL);
    return f != NULL && f->kind == VELO_LT_FUTURE ? cc_resolve_tvar(f->elem)
                                                  : NULL;
}

/* Append an instruction; returns its index (-1 on OOM). */
int
emit(compiler_t *co, velo_opcode_t op, int32_t arg)
{
    velo_chunk_t *ch = co->chunk;
    if (ch->count == ch->cap) {
        size_t newcap = ch->cap == 0 ? 16 : ch->cap * 2;
        velo_instr_t *grown = realloc(ch->code, newcap * sizeof(*grown));
        if (grown == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return -1;
        }
        ch->code = grown;
        ch->cap = newcap;
    }
    record_position(co, ch->count);
    ch->code[ch->count] = (velo_instr_t){.op = (uint8_t)op, .arg = arg};
    return (int)ch->count++;
}

/* emit, plus the result-kind row (note_rkind) for an opcode whose pushed
 * kind the walker cannot derive from the opcode and the chunk's tables. */
int
emit_rk(compiler_t *co, velo_opcode_t op, int32_t arg, velo_vm_kind_t kind)
{
    int at = emit(co, op, arg);
    note_rkind(co, at, kind);
    return at;
}

/* Record that the instruction at @p at is a PARK whose cancel chain is
 * @p head. The key is the RESUME pc the park saves — the op
 * itself for one that re-runs on resume, the next index for SLEEP /
 * COOP_TICK / SELECT_WAIT and (S4) a CALL / CALL_VALUE / CALL_METHOD, whose
 * CALLER frame is suspended past the call while the callee frames run
 * (velo_cancel_head_t). Rows arrive in emission
 * order, so they ascend; a repeated key can only be two ADJACENT parks
 * (SLEEP, then a re-running park op), and nothing armed between them emitted
 * code, so their chains agree — asserted, and the first row kept. */
static void
note_park_head(compiler_t *co, int at, velo_opcode_t op, int32_t head)
{
    if (co->cplan == NULL || co->in_landing || at < 0 || co->failed) {
        return;
    }
    uint32_t key = (uint32_t)at;
    if (op == VELO_OP_SLEEP || op == VELO_OP_COOP_TICK ||
        op == VELO_OP_SELECT_WAIT || op == VELO_OP_CALL ||
        op == VELO_OP_CALL_VALUE || op == VELO_OP_CALL_METHOD) {
        /* Resumed at the NEXT instruction — a CALL's caller frame saves the
         * pc past the call. */
        key++;
    }
    if (co->ncnotes > 0 && co->cnotes[co->ncnotes - 1].resume_pc >= key) {
        assert(co->cnotes[co->ncnotes - 1].resume_pc == key &&
               co->cnotes[co->ncnotes - 1].head == head);
        return;
    }
    if (co->ncnotes == co->cnotes_cap) {
        size_t nc = co->cnotes_cap == 0 ? 8 : co->cnotes_cap * 2;
        void *g = realloc(co->cnotes, nc * sizeof *co->cnotes);
        if (g == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return;
        }
        co->cnotes = g;
        co->cnotes_cap = nc;
    }
    co->cnotes[co->ncnotes].resume_pc = key;
    co->cnotes[co->ncnotes].head = head;
    co->ncnotes++;
}

/* Record that the GEN_YIELD at @p at (of YIELD @p node) resumes at the next
 * instruction: the key its CLOSE landing is found by when the
 * suspended instance is abandoned. Only in a chunk with a gen plan. */
void
note_gen_yield(compiler_t *co, int at, const velo_ast_node_t *node)
{
    if (co->gplan == NULL || co->in_landing || at < 0 || co->failed) {
        return;
    }
    if (co->ngyields == co->gyields_cap) {
        size_t nc = co->gyields_cap == 0 ? 8 : co->gyields_cap * 2;
        void *g = realloc(co->gyields, nc * sizeof *co->gyields);
        if (g == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return;
        }
        co->gyields = g;
        co->gyields_cap = nc;
    }
    co->gyields[co->ngyields].resume_pc = (uint32_t)at + 1;
    co->gyields[co->ngyields].node = node;
    co->ngyields++;
}

/* The region operand of destination @p d (velo_lang_exit_plan_store_dest's
 * answer): 0 for the frame's own region, else 1 + its hidden local. */
static int32_t
ll_dest_operand(compiler_t *co, int d, const velo_ast_node_t *at)
{
    if (d < 0) {
        return 0;
    }
    if (d >= (int)(sizeof co->ll_dest_slot1 / sizeof co->ll_dest_slot1[0]) ||
        co->ll_dest_slot1[d] <= 0) {
        co_fail(co, VELO_ERROR_LANG_RUNTIME, at,
                "internal: a long-lived store's destination has no local");
        return 0;
    }
    return co->ll_dest_slot1[d];
}

int32_t
ll_dest_arg(compiler_t *co, const velo_ast_node_t *store)
{
    return ll_dest_operand(co, velo_lang_exit_plan_store_dest(co->xplan, store),
                           store);
}

int32_t
ll_placed_dest_arg(compiler_t *co, const velo_ast_node_t *placed)
{
    return ll_dest_operand(
        co, velo_lang_exit_plan_placed_dest(co->xplan, placed), placed);
}

/* Emit a PARK opcode and key its cancel chain: the plan's park at (@p node,
 * @p joining_scope), whose head velo_lang_cancel_plan_run_head decides. A
 * node the plan does not list is no park at all (an UNBOUNDED channel's
 * send, a simple `@extern`, a `for` over a List) and is not keyed; the
 * driver's assert catches a cancel that ever lands on an unkeyed park. ONE
 * helper for every park site, so a new park kind is keyed by construction
 * the moment it is emitted through here. */
int
emit_park(compiler_t *co, velo_opcode_t op, int32_t arg,
          const velo_ast_node_t *node, int32_t joining_scope)
{
    int at = emit(co, op, arg);
    if (at >= 0 &&
        (op == VELO_OP_CALL || op == VELO_OP_CALL_VALUE ||
         op == VELO_OP_CALL_METHOD) &&
        velo_lang_recursion_plan_guards(co->rplan, node)) {
        co->chunk->code[at].flags |= VELO_INSTR_DEPTH_GUARD;
    }
    if (at >= 0 && !co->in_landing && co->program != NULL &&
        (op == VELO_OP_IO_READ || op == VELO_OP_IO_WRITE ||
         op == VELO_OP_PRINT || op == VELO_OP_FOR_ITER ||
         op == VELO_OP_CALL_NATIVE) &&
        velo_lang_file_park_site(node)) {
        co->chunk->code[at].flags |= VELO_INSTR_FILE_PARK;
    }
    if (co->cplan != NULL && !co->in_landing) {
        const velo_lang_cancel_park_t *pk =
            velo_lang_cancel_plan_find(co->cplan, node, joining_scope);
        /* A NATIVE-only park (a call into a callee whose only
         * park POSITION is an `accept_tls` / `connect_tls`) is no park here:
         * the callee's frames never suspend. */
        if (pk != NULL && (pk->backends & VELO_LANG_CANCEL_ON_VM) != 0) {
            note_park_head(co, at, op,
                           velo_lang_cancel_plan_run_head(
                               co->cplan, pk, VELO_LANG_CANCEL_ON_VM));
        }
    }
    return at;
}

/* Emit a JOIN park — a Domain's fall-through or escape-edge DOMAIN_JOIN of
 * the scope at depth @p scope — keyed on the EXPLICIT pair the site holds
 * (§4.3): @p node is the WITH for the fall-through join and
 * the ESCAPING node for an escape edge's. Its plan head is that scope's own
 * cancel-join, whose successor is what was armed at the scope's ENTRY — so
 * the block's defers, already inlined before this join, never run twice; a
 * head read off co->n_defers here would name them again.
 *
 * A join the plan does not list is a site keyed on the wrong node: asserted
 * in Debug (the native twin's un-noted state is loud the same way), and in
 * Release keyed as owing NOTHING rather than left
 * unkeyed: a cancel there runs no
 * chain and the driver's cleanup join joins every scope, never a partial
 * chain. (The escape edge of a FALLIBLE generator pull — `for v in g()!`
 * inside a Domain — keys on the pull site's `!` node, which is exactly what
 * the plan walks.) */
/* Key the S0 recorder (exit_plan.h) on @p key — an escaping
 * statement or `!`, a BLOCK at its fall-through, or NULL — opening a new
 * emission of that edge; returns the key to restore. A cancel LANDING
 * compiles defer bodies the exit plan does not describe: never keyed. */
const velo_ast_node_t *
exit_rec_enter(compiler_t *co, const velo_ast_node_t *key)
{
    const velo_ast_node_t *saved = co->exit_rec_key;
    co->exit_rec_key = co->in_landing ? NULL : key;
    VELO_LANG_EXIT_REC_BEGIN(VELO_LANG_EXIT_REC_VM, co->exit_rec_key);
    return saved;
}

static int
emit_join_park(compiler_t *co, const velo_ast_node_t *node, int scope)
{
    int at = emit(co, VELO_OP_DOMAIN_JOIN, 0);
    if (!co->in_landing) {
        /* S0 recorder: an escape's join is keyed on the escape (already
         * open); a fall-through join opens its WITH's own emission. */
        if (node->kind == VELO_AST_WITH) {
            VELO_LANG_EXIT_REC_BEGIN(VELO_LANG_EXIT_REC_VM, node);
        }
        VELO_LANG_EXIT_REC_NOTE(VELO_LANG_EXIT_REC_VM, node,
                                VELO_LANG_EXIT_OB_JOIN, NULL, (uint32_t)scope);
    }
    if (co->cplan != NULL && !co->in_landing) {
        const velo_lang_cancel_park_t *pk =
            velo_lang_cancel_plan_find(co->cplan, node, scope);
        /* Loud in Debug, as the native twin's post-walk check is. */
        assert(pk != NULL);
        note_park_head(co, at, VELO_OP_DOMAIN_JOIN,
                       pk != NULL ? velo_lang_cancel_plan_run_head(
                                        co->cplan, pk, VELO_LANG_CANCEL_ON_VM)
                                  : -1);
    }
    return at;
}

/* An exit edge's DOMAIN_JOIN (emit_join_park): a fault there — a child
 * failed — comes after the scope is popped, so it owes @p owing, the
 * obligation after the join (exit_plan.h's fault_next). */
void
emit_join_park_owing(compiler_t *co, const velo_ast_node_t *node, int scope,
                     int32_t owing)
{
    fault_note(co, owing);
    (void)emit_join_park(co, node, scope);
    fault_note(co, co->fault_cur);
}

/* Add a constant of static slot kind @p kind, returning its pool index (-1 on
 * OOM). THE one writer of both columns: the value and the
 * kind the walker reads for its CONST, grown together so they cannot drift.
 * Callers go through the typed wrappers below, which spell the kind once
 * beside the constructor. */
int
add_const(compiler_t *co, velo_lang_value_t v, velo_vm_kind_t kind)
{
    velo_chunk_t *ch = co->chunk;
    /* A constant is a scalar: one bare slot. */
    assert(!kind_is_cell(kind));
    if (ch->nconsts == ch->consts_cap) {
        size_t newcap = ch->consts_cap == 0 ? 8 : ch->consts_cap * 2;
        int64_t *grown = realloc(ch->consts, newcap * sizeof(*grown));
        if (grown == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return -1;
        }
        ch->consts = grown;
        velo_vm_kind_t *kinds =
            realloc(ch->const_kinds, newcap * sizeof(*kinds));
        if (kinds == NULL) {
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return -1;
        }
        ch->const_kinds = kinds;
        ch->consts_cap = newcap;
    }
    /* the slot by the codec (slot.h): a float its bits, a bool 0/1 (a
     * constant is always a bare kind) */
    ch->consts[ch->nconsts] = velo_lang_slot_of((velo_lang_type_kind_t)kind, v);
    ch->const_kinds[ch->nconsts] = kind;
    return (int)ch->nconsts++;
}

int
add_const_int(compiler_t *co, int64_t v)
{
    return add_const(co, velo_lang_int(v), VELO_LT_INT);
}

int
add_const_bool(compiler_t *co, bool v)
{
    return add_const(co, velo_lang_bool(v), VELO_LT_BOOL);
}

int
add_const_none(compiler_t *co)
{
    return add_const(co, velo_lang_none(), VELO_LT_NONE);
}

/* Intern owned @p bytes (freed here) as a chunk string literal (minted once,
 * pushed by every MAKE_STRING); returns its index (-1 on OOM). */
int
store_str_lit(compiler_t *co, char *bytes, size_t n)
{
    velo_chunk_t *ch = co->chunk;
    if (ch->nstr_lits == ch->str_lits_cap) {
        size_t newcap = ch->str_lits_cap == 0 ? 8 : ch->str_lits_cap * 2;
        struct velo_lang_string **grown = (struct velo_lang_string **)realloc(
            (void *)ch->str_lits, newcap * sizeof(*grown));
        if (grown == NULL) {
            free(bytes);
            co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
            return -1;
        }
        ch->str_lits = grown;
        ch->str_lits_cap = newcap;
    }
    struct velo_lang_string *lit = velo_lang_string_intern(bytes, n);
    free(bytes);
    if (lit == NULL) {
        co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
        return -1;
    }
    ch->str_lits[ch->nstr_lits] = lit;
    return (int)ch->nstr_lits++;
}

/* Unescape a string literal @p lexeme and add it to the chunk's string-literal
 * table; returns its index (-1 on OOM). */
int
add_str_lit(compiler_t *co, const char *lexeme, uint32_t len)
{
    char *bytes = NULL;
    size_t n = 0;
    if (!velo_lang_string_unescape(lexeme, len, &bytes, &n)) {
        co_fail(co, VELO_ERROR_OUT_OF_MEMORY, NULL, "out of memory");
        return -1;
    }
    return store_str_lit(co, bytes, n);
}
