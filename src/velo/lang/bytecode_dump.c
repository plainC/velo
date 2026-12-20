/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* `--dump-bytecode`. The contract and the format
 * are bytecode_dump.h's. */

#include "velo/lang/bytecode_dump.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h> /* getenv (VELO_VM_KINDS=map) */
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/bytecode.h"
#include "velo/lang/cgkeyed.h" /* velo_cg_slot_to_f64 (a float constant) */
#include "velo/lang/string.h"
#include "velo/lang/value.h"
#include "velo/lang/vm.h"
#include "velo/lang/vm_kinds.h" /* velo_lang_vm_kind_name (the kind columns) */

/* @p len bytes of @p s, quoted, every byte outside printable ASCII (and the
 * quote and backslash) as \xNN, so the listing is one line per entry. */
static void
dump_bytes(const char *s, size_t len, FILE *out)
{
    fputc('"', out);
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)s[i];
        if (ch < 0x20 || ch > 0x7e || ch == '"' || ch == '\\') {
            fprintf(out, "\\x%02x", ch);
        } else {
            fputc(ch, out);
        }
    }
    fputc('"', out);
}

static void
dump_const(int64_t slot, velo_vm_kind_t kind, FILE *out)
{
    /* The pool holds SLOTS; the kind column says how to read
     * each one (slot.h's codec), exactly as CONST's consumers do. */
    switch (kind) {
    case VELO_LT_INT:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR:
        fprintf(out, "int %" PRId64, slot);
        return;
    case VELO_LT_FLOAT:
        fprintf(out, "float %.17g", velo_cg_slot_to_f64(slot));
        return;
    case VELO_LT_BOOL:
        fprintf(out, "bool %s", slot != 0 ? "True" : "False");
        return;
    case VELO_LT_NONE:
        fprintf(out, "none");
        return;
    default:
        break;
    }
    fprintf(out, "<%s %" PRId64 ">", velo_lang_vm_kind_name(kind), slot);
}

static void
dump_chunk(const velo_lang_function_t *fn, FILE *out)
{
    /* The map column is opt-in (VELO_VM_KINDS=map): it exists only in a
     * Debug build, and the listing must not differ by build type. */
    const char *kinds_env = getenv("VELO_VM_KINDS");
    bool dump_map = kinds_env != NULL && strcmp(kinds_env, "map") == 0;
    const velo_chunk_t *ch = &fn->chunk;
    fprintf(out, "chunk ");
    if (fn->method_of != NULL) {
        fprintf(out, "%.*s.", (int)fn->method_of->text_len,
                fn->method_of->text);
    }
    fprintf(out, "%.*s@%u: %zu instrs, %zu consts, %zu strs\n",
            (int)fn->name_len, fn->name != NULL ? fn->name : "",
            fn->decl != NULL ? fn->decl->line : 0u, ch->count, ch->nconsts,
            ch->nstr_lits);
    fprintf(out, "  frame: arity %d, %zu locals, %zu scope slots\n", fn->arity,
            ch->nlocals, ch->nscope_slots);
    /* The slot kinds: each local's static kind, the
     * result-kind rows -- what the kind walker reads. */
    for (size_t i = 0; i < ch->nlocals; i++) {
        const velo_local_entry_t *row = &ch->locals[i];
        fprintf(out, "  local %zu: %.*s kind %s\n", i,
                row->len > 0 ? (int)row->len : 6,
                row->len > 0 ? row->name : "<temp>",
                velo_lang_vm_kind_name(row->slot_kind));
    }
    for (size_t i = 0; i < ch->nrkinds; i++) {
        fprintf(out, "  rkind @%" PRIu32 ": %s", ch->rkinds[i].at,
                velo_lang_vm_kind_name(ch->rkinds[i].kind));
        if (ch->rkinds[i].view > 0) {
            fprintf(out, " view=sdecl %" PRId32, ch->rkinds[i].view - 1);
        }
        fputc('\n', out);
    }
    for (size_t i = 0; i < ch->nsdecls; i++) {
        const velo_ast_node_t *d = ch->sdecls[i];
        fprintf(out, "  sdecl %zu: %.*s@%u\n", i,
                d != NULL ? (int)d->text_len : 0,
                d != NULL && d->text != NULL ? d->text : "",
                d != NULL ? d->line : 0u);
    }
    for (size_t i = 0; i < ch->nmcalls; i++) {
        fprintf(out, "  mcall %zu: %.*s/%d (%d slots)\n", i,
                (int)ch->mcalls[i].name_len,
                ch->mcalls[i].name != NULL ? ch->mcalls[i].name : "",
                ch->mcalls[i].argc, ch->mcalls[i].argslots);
    }
    for (size_t i = 0; i < ch->ncancel_heads; i++) {
        fprintf(out, "  cancel-head %zu: resume %" PRIu32 " landing ", i,
                ch->cancel_heads[i].resume_pc);
        if (ch->cancel_heads[i].landing_pc == VELO_CANCEL_HEAD_END) {
            fprintf(out, "end\n");
        } else {
            fprintf(out, "%" PRIu32 "\n", ch->cancel_heads[i].landing_pc);
        }
    }
    for (size_t i = 0; i < ch->nfault_heads; i++) {
        fprintf(out, "  fault-head %zu: from %" PRIu32 " landing ", i,
                ch->fault_heads[i].resume_pc);
        if (ch->fault_heads[i].landing_pc == VELO_CANCEL_HEAD_END) {
            fprintf(out, "end\n");
        } else {
            fprintf(out, "%" PRIu32 "\n", ch->fault_heads[i].landing_pc);
        }
    }
    for (size_t i = 0; i < ch->nconsts; i++) {
        fprintf(out, "  const %zu: ", i);
        dump_const(ch->consts[i], ch->const_kinds[i], out);
        fputc('\n', out);
    }
    for (size_t i = 0; i < ch->nstr_lits; i++) {
        fprintf(out, "  str %zu: ", i);
        if (ch->str_lits[i] != NULL) {
            dump_bytes(velo_lang_str_bytes(ch->str_lits[i]),
                       velo_lang_str_len(ch->str_lits[i]), out);
        }
        fputc('\n', out);
    }
    size_t pos = 0;
    const char *last_path = NULL;
    for (size_t pc = 0; pc < ch->count; pc++) {
        for (; pos < ch->npositions && ch->positions[pos].at <= pc; pos++) {
            const velo_pos_entry_t *p = &ch->positions[pos];
            fprintf(out, "  @%u:%u", p->line, p->col);
            /* The module path only where it changes within the chunk. */
            if (p->path != NULL &&
                (last_path == NULL || strcmp(p->path, last_path) != 0)) {
                fprintf(out, " %s", p->path);
            }
            last_path = p->path;
            fputc('\n', out);
        }
        const velo_instr_t *in = &ch->code[pc];
        const velo_op_info_t *info = velo_op_info(in->op);
        fprintf(out, "  %04zu %s", pc, velo_op_name(in->op));
        if (info == NULL || info->arg_kind != VELO_OPARG_NONE) {
            fprintf(out, " %" PRId32, in->arg);
        }
        if (ch->kind_map != NULL && dump_map) {
            /* The kind walk's map row (a Debug build with
             * VELO_VM_KINDS=map, so the default listing is the same in every
             * build type -- DEC-563-8 diffs it): the operand depth at this
             * pc, or the marker, after the `OP arg` the system tests pin. */
            uint8_t d = ch->kind_map[pc * ch->kind_map_width];
            if (d == VELO_VM_KIND_MAP_UNREACHED) {
                fprintf(out, "  ; unreached");
            } else if (d == VELO_VM_KIND_MAP_LANDING) {
                fprintf(out, "  ; landing");
            } else if (d == VELO_VM_KIND_MAP_GUARD) {
                fprintf(out, "  ; guard");
            } else {
                fprintf(out, "  ; depth %u", (unsigned)d);
            }
        }
        fputc('\n', out);
    }
}

size_t
velo_lang_bytecode_dump(const velo_lang_program_t *prog, FILE *out)
{
    if (prog == NULL || out == NULL) {
        return 0;
    }
    for (size_t f = 0; f < prog->count; f++) {
        dump_chunk(&prog->functions[f], out);
    }
    return prog->count;
}
