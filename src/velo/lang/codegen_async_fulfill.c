/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_async_fulfill.c
 * @brief C backend, async lowering: the child side of the spawn boundary.
 *
 * A spawned child fulfilling the result future its owner awaits
 * (lower_child_future_fulfill): the by-reference region open and close, the
 * struct move into the child's region, and the handle-pool arguments
 * (cg_handle_pool_args). The spawn side is codegen_async_spawn.c; the seam is
 * codegen_async_internal.h.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_INTERNAL */

/* Open a by-ref fulfill: create a fresh REGION the child owns, fault the future
 * on OOM, else enter the `else {` block (indent++). The caller then emits the
 * copy line (deep-copying INTO velo_region_arena(velo__rgn), assigning
 * velo__copy) and calls region_fulfill_close. */
static void
region_fulfill_open(cg_t *cg, cx_node_t *seq)
{
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "velo_region_t *velo__rgn = velo_region_create(0);\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if (velo__rgn == NULL) {\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "    velo_promise_fail(velo__t->velo__future, "
                        "VELO_ERROR_OUT_OF_MEMORY);\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "} else {\n"));
    cg->indent++;
}

/* Close a by-ref fulfill: seal the region, then publish {value, region} through
 * the future so the owner adopts the region and keeps the value alive. @p
 * val_type is the payload's value C type ("void *" for a pointer result,
 * "velo_cgproto" for a by-value one). Exits the `else {` block (indent--). The
 * anonymous payload struct's layout matches the one the await read site
 * declares (identical members), and velo_future_get is a byte memcpy. */
static void
region_fulfill_close(cg_t *cg, cx_node_t *seq, const char *val_type)
{
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "velo_region_detach(velo__rgn);\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_textf(cg,
                     "struct { %s velo__v; velo_region_t *velo__rgn; } "
                     "velo__pl = { velo__copy, velo__rgn };\n",
                     val_type));
    /* The REGION-carrying fulfil, not the plain one: it records the region on
     * the future so a consumer that never reads this value can still reclaim it
     * instead of orphaning it (a multi-case select's LOSING arm
     * fulfils exactly like this and is never read). Reading the payload back to
     * recover the region is not available to a generic sweep: its offset
     * depends on val_type, which is "void *" here but velo_cgproto / an
     * errunion / a tuple at the sibling call sites. */
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "velo_promise_fulfill_region(velo__t->velo__future, "
                        "&velo__pl, sizeof velo__pl, velo__rgn);\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
}

/* @ref cg_handle_pool_args (codegen_async_internal.h). */
const char *
cg_handle_pool_args(const cg_t *cg)
{
    return cg->native_has_sockets
               ? (cg->native_has_files ? "velo__sockets, velo__files"
                                       : "velo__sockets, "
                                         "(velo_lang_file_pool_t *)0")
               : (cg->native_has_files ? "(velo_lang_socket_pool_t *)0, "
                                         "velo__files"
                                       : "(velo_lang_socket_pool_t *)0, "
                                         "(velo_lang_file_pool_t *)0");
}

/* The copy of @p src into the region through velo_cguser_move_<S>, into a
 * holder velo__h this declares. Before region_fulfill_close_moved. */
static void
emit_struct_move_to_region(cg_t *cg, cx_node_t *seq, const velo_ast_node_t *sd,
                           const struct velo_lang_type *inst, const char *dest,
                           const char *src)
{
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_textf(cg, "%s = ", dest));
    cx_push(cg, seq, cx_struct_move_cname(cg, sd, inst));
    cx_push(cg, seq,
            cx_textf(cg,
                     "(velo_region_arena(velo__rgn), %s, velo_cgdict_ii_new("
                     "velo_region_arena(velo__rgn), (const int64_t *)0, "
                     "(const int64_t *)0, 0), velo__h, %s);\n",
                     src, cg_handle_pool_args(cg)));
}

/* region_fulfill_close for a payload that carries moved handles: the cell gets
 * the region and the holder. @p sessions: the child's TLS sessions join them
 * (cg_result_keeps_sessions). */
static void
region_fulfill_close_moved(cg_t *cg, cx_node_t *seq, const char *val_type,
                           bool sessions)
{
    if (sessions) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo_lang_handle_hold_sessions(velo__h, "
                            "velo__t->velo__future, velo__sockets);\n"));
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "velo_region_detach(velo__rgn);\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_textf(cg,
                     "struct { %s velo__v; velo_region_t *velo__rgn; } "
                     "velo__pl = { velo__copy, velo__rgn };\n",
                     val_type));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "velo_lang_handle_holder_fulfill(velo__t->velo__future,"
                        " &velo__pl, sizeof velo__pl, velo__rgn, velo__h);\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
}

/* Emit a child's `velo_promise_fulfill(...)`. A scalar result is copied by
 * value from the result field. A boundary-copyable struct (@p struct_result is
 * the struct decl, else NULL), List/Set/Dict (@p container_result), string (@p
 * str_result), or sum/protocol (@p cgproto_result) is BY-REFERENCE: the child
 * deep-copies it into a fresh REGION it creates (velo_region_arena) — NOT the
 * owner's arena — detaches it, and publishes {value, region} through the
 * future. The owner ADOPTS the region on await (so it outlives the child, which
 * frees only its own arena) and destroys it at terminate. Ownership transfers;
 * nothing writes the owner's arena from this (possibly remote) child, so it is
 * race-free across cores — the future's seq_cst fulfill/get is the
 * happens-before edge. (This replaces the old copy-into-the-owner's-arena,
 * which raced a multi-core owner.) */
cx_node_t *
lower_child_future_fulfill(cg_t *cg, const velo_ast_node_t *struct_result,
                           const velo_ast_node_t *moved_struct,
                           const struct velo_lang_type *struct_result_inst,
                           cg_ctype_t container_result,
                           const struct velo_lang_type *container_type,
                           const velo_ast_node_t *container_elem_struct,
                           bool container_minted, bool str_result,
                           bool cgproto_result,
                           const struct velo_lang_type *eu_result,
                           const struct velo_lang_type *tup_result,
                           const struct velo_lang_type *array_result,
                           cg_ctype_t moved_handle,
                           const struct velo_lang_type *fn_result, bool is_void)
{
    cx_node_t *seq = cx_seq(cg);
    /* struct_result_inst is the child's declared result, whichever arm below
     * settles it. */
    bool sessions =
        !is_void && cg_result_keeps_sessions(cg, struct_result_inst);
    bool eu_moves = eu_result != NULL && eu_ok_ctype(eu_result) == CT_STRUCT &&
                    struct_type_moves_handles(cg, eu_ok_type(eu_result));
    bool eu_handle =
        eu_result != NULL && (eu_ok_ctype(eu_result) == CT_SOCKET ||
                              eu_ok_ctype(eu_result) == CT_FILE);
    if (sessions && moved_struct == NULL && !eu_moves && !eu_handle) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo_lang_handle_keep_sessions("
                            "velo__t->velo__future, velo__sockets);\n"));
    }
    if (moved_struct != NULL) {
        /* A struct holding handles: copied like any struct result, and each
         * handle this task owns leaves its pools for a holder the future owns
         * beside the region (velo/lang/handle_move.h). */
        region_fulfill_open(cg, seq);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo_lang_handle_holder_t *velo__h = "
                            "velo_lang_handle_holder_create();\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "struct "));
        const struct velo_lang_type *moved_inst =
            struct_decl_is_generic(moved_struct)
                ? tsubst_deep(tsubst_resolve(struct_result_inst))
                : NULL;
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_struct_cname, moved_struct->mod_id,
                             moved_struct, NULL, moved_inst, 0, NULL));
        cx_push(cg, seq, cx_text(cg, " *velo__copy;\n"));
        emit_struct_move_to_region(cg, seq, moved_struct, moved_inst,
                                   "velo__copy", "velo__t->velo__result");
        region_fulfill_close_moved(cg, seq, "void *", sessions);
        return seq;
    }
    if (is_void) {
        /* A None/result-less child has no velo__result field to fulfill from.
         * Its future is always NULL (None can't be awaited for a value), so
         * this never runs — but it is still emitted, so fulfill with no value
         * rather than reference the absent field. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo_promise_fulfill(velo__t->velo__future, "
                            "(const void *)0, "
                            "0);\n"));
        return seq;
    }
    if (struct_result != NULL) {
        /* velo_cguser_<T>___I___copy is NULL-safe and deep-copies the by-value
         * fields into the region; the copy's pointer is published with the
         * region. */
        region_fulfill_open(cg, seq);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_struct_cname, struct_result->mod_id,
                             struct_result, NULL, struct_result_inst, 0, NULL));
        cx_push(cg, seq, cx_text(cg, " *velo__copy = "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_copy_cname, struct_result->mod_id,
                             struct_result, NULL, struct_result_inst, 0, NULL));
        cx_push(cg, seq,
                cx_text(cg, "(velo_region_arena(velo__rgn), "
                            "velo__t->velo__result);\n"));
        region_fulfill_close(cg, seq, "void *");
        return seq;
    }
    if (fn_result != NULL) {
        /* A FUNCTION-VALUE result (p29): the record a child
         * minted lives in the child's arena, freed right after the join --
         * so re-mint it (and its captures) into the region through the
         * signature's dispatcher and publish the copy's pointer with the
         * region, exactly as a struct result above; a capture-less static
         * record comes back as itself. The owner's await reads it as a
         * `void *` by-ref payload (boundary_value_is_byref names CT_FUNC). */
        region_fulfill_open(cg, seq);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo_cgclosure_%s *velo__copy = velo_cgclosure_copy_"
                         "%s(velo_region_arena(velo__rgn), "
                         "velo__t->velo__result);\n",
                         fn_mangle_of(cg, fn_result),
                         fn_mangle_of(cg, fn_result)));
        region_fulfill_close(cg, seq, "void *");
        return seq;
    }
    if (container_result != CT_OTHER) {
        /* A List/Set/Dict result deep-copied into the region; the copy's
         * pointer is published with the region. A bare container OF STRUCTS
         * routes each element/value through the generated <pfx><S>__rec helper
         * (seeding a fresh src->copy map so cycles/sharing among the elements
         * survive); any other container uses the (NULL-safe) velo_cg*_dup, a
         * List routing by its element type (str vs slot). */
        region_fulfill_open(cg, seq);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, container_c_type(container_result)));
        cx_push(cg, seq, cx_text(cg, " *velo__copy = "));
        if (container_minted) {
            /* a container no flat dup copies -- the minted copy
             * generator's CROSSING helper (the E5 cell answered
             * ARG_COPY_CONTAINER_CC), under a fresh seen map so aliases in
             * the result stay aliases in the owner's copy. */
            char ccn[CG_CNAME_BUF_MAX];
            if (!cg_copy_minted_name(cg, container_type, CG_COPY_CROSSING, ccn,
                                     sizeof ccn)) {
                cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                        "a container result has no minted copy");
                return seq;
            }
            cx_push(cg, seq,
                    cx_textf(cg,
                             "%s(velo_region_arena(velo__rgn), "
                             "velo__t->velo__result, "
                             "velo_cgdict_ii_new(velo_region_arena(velo__rgn),"
                             " (const int64_t *)0, (const int64_t *)0, "
                             "0));\n",
                             cx_intern(cg, ccn, (uint32_t)strlen(ccn) + 1)));
        } else if (container_elem_struct != NULL) {
            cx_push(cg, seq,
                    cx_delegate2(
                        cg, cx_emit_user_name_pfx,
                        container_elem_struct->mod_id, container_elem_struct,
                        container_copy_pfx(container_result), NULL, 0, NULL));
            cx_push(cg, seq,
                    cx_text(cg, VELO_MANGLE_JOINT_INTERNAL
                            "rec(velo_region_arena(velo__rgn), "
                            "velo__t->velo__result, "
                            "velo_cgdict_ii_new(velo_region_arena(velo__rgn),"
                            " (const int64_t *)0, (const int64_t *)0, "
                            "0));\n"));
        } else if (container_elem_is_fn(container_type)) {
            /* A List / Dict of FUNCTION VALUES: the element
             * signature's per-element dup re-mints every record into the
             * region (the raw slot dup would publish pointers into this
             * child's dying arena). */
            cx_push(cg, seq,
                    cx_textf(cg,
                             "%s%s(velo_region_arena(velo__rgn), "
                             "velo__t->velo__result);\n",
                             container_fn_dup_pfx(container_result),
                             fn_mangle_of(
                                 cg, container_elem_type_of(container_type))));
        } else {
            /* An ARRAY-element container's dup takes the element format
             * between the arena and the value (container_dup_dtype_name, the
             * one owner of that argument); every other dup takes neither. */
            const char *cdt = container_dup_dtype_name(container_type);
            cx_push(cg, seq,
                    cx_text(cg, container_dup_fn(
                                    container_result,
                                    container_elem_ctype_of(container_type))));
            cx_push(cg, seq, cx_text(cg, "(velo_region_arena(velo__rgn), "));
            if (cdt != NULL) {
                cx_push(cg, seq, cx_textf(cg, "VELO_DTYPE_%s, ", cdt));
            }
            cx_push(cg, seq, cx_text(cg, "velo__t->velo__result);\n"));
        }
        region_fulfill_close(cg, seq, "void *");
        return seq;
    }
    if (array_result != NULL) {
        /* An `Array`/`Tensor` result: the descriptor AND its
         * 64-aligned block live in the child's arena, freed right after the
         * join — so deep-copy both into the region (velo_cgarray_copy, THE one
         * crossing copy; a view is materialized there) and publish the copy's
         * pointer with the region, exactly as the str/struct results beside
         * this do. */
        const char *dt = cg_array_dtype_name(array_result);
        if (dt == NULL) {
            cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                    "an Array result could not be named natively");
            return seq;
        }
        region_fulfill_open(cg, seq);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo_cgarray *velo__copy = velo_cgarray_copy("
                         "velo_region_arena(velo__rgn), VELO_DTYPE_%s, "
                         "velo__t->velo__result);\n",
                         dt));
        region_fulfill_close(cg, seq, "void *");
        return seq;
    }
    if (str_result) {
        /* A string result: its velo_cgstr header + bytes live in the child's
         * arena, freed right after the join — so deep-copy (velo_cgstr_dup)
         * into the region and publish the copy's pointer with the region. */
        region_fulfill_open(cg, seq);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo_cgstr *velo__copy = velo_cgstr_dup("
                            "velo_region_arena(velo__rgn), "
                            "velo__t->velo__result);\n"));
        region_fulfill_close(cg, seq, "void *");
        return seq;
    }
    if (cgproto_result) {
        /* A SUM or PROTOCOL result: the {tag, obj} velo_cgproto's obj lives in
         * the child's arena (freed right after the join), so deep-copy it into
         * the region via velo_cgproto_copy (tag-dispatch to the obj struct's
         * copy) and publish the copy BY VALUE (the 16-byte {tag, obj})
         * alongside the region — obj now points into the region the owner
         * adopts. */
        region_fulfill_open(cg, seq);
        /* A value behind a protocol holding a File / Socket / Chan is
         * refused by the copy (DEC-ND-6): the child still fulfils, with the
         * note in the region under VELO_CGPROTO_REFUSED_TAG, and the await
         * that reads it faults (emit_await_region_read_ex). */
        const bool refuses = program_has_refusal_capable(cg);
        if (refuses) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "velo_cgcross_open(true);\n"));
        }
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo_cgproto velo__copy = velo_cgproto_copy("
                            "velo_region_arena(velo__rgn), "
                            "velo__t->velo__result);\n"));
        if (refuses) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "if (velo_cgcross_close()) {\n"
                                "    velo__copy = (velo_cgproto){"
                                "VELO_CGPROTO_REFUSED_TAG, (void *)"
                                "velo_cgcross_keep(velo_region_alloc("
                                "velo__rgn, sizeof(velo_lang_cross_what_t)))"
                                "};\n}\n"));
        }
        region_fulfill_close(cg, seq, "velo_cgproto");
        return seq;
    }
    if (eu_result != NULL) {
        /* A FALLIBLE child's result — the by-value union. The error half's
         * obj lives in the child's arena, so deep-copy it (velo_cgproto_copy)
         * into the region; a str ok half is dup'd the same way; a
         * boundary-copyable STRUCT ok half is deep-copied via
         * its own generated velo_cguser_<S>___I___copy (the SAME struct-copy fn
         * a plain, non-fallible struct result calls above — one copy of
         * the struct-dup logic, not two); a scalar ok half rides the
         * by-value copy untouched. The is_err test guards the copies — the
         * ZEROED other half must never be walked. Published BY VALUE
         * alongside the region (the owner adopts it), exactly the
         * sum-result shape with the ok half riding along. */
        char eun[CG_CNAME_BUF_MAX];
        if (!eu_cname_buf_sync_moved(cg, eu_result, eun, sizeof eun)) {
            cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                    "a fallible child's union could not be named natively");
            return seq;
        }
        /* strlen+1: the name feeds %s (see the await-park intern note). */
        const char *eud = cx_intern(cg, eun, (uint32_t)strlen(eun) + 1);
        if (eu_moves) {
            /* The ok half moves as the plain moved struct above does; an
             * error half leaves the holder empty. */
            region_fulfill_open(cg, seq);
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "velo_lang_handle_holder_t *velo__h = "
                                "velo_lang_handle_holder_create();\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_textf(cg, "%s velo__copy = ", eud));
            cx_push(cg, seq, cx_text(cg, "velo__t->velo__result;\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "if (velo__copy.velo__is_err) {\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "    velo__copy.velo__err = velo_cgproto_copy("
                                "velo_region_arena(velo__rgn), "
                                "velo__copy.velo__err);\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "} else {\n"));
            cg->indent++;
            const struct velo_lang_type *ok =
                tsubst_resolve(eu_ok_type(eu_result));
            const velo_ast_node_t *ok_sd = nominal_decl(ok);
            emit_struct_move_to_region(
                cg, seq, ok_sd,
                struct_decl_is_generic(ok_sd) ? tsubst_deep(ok) : NULL,
                "velo__copy.velo__ok", "velo__copy.velo__ok");
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
            region_fulfill_close_moved(cg, seq, eud, sessions);
            return seq;
        }
        if (eu_ok_ctype(eu_result) == CT_SOCKET ||
            eu_ok_ctype(eu_result) == CT_FILE) {
            bool sock = eu_ok_ctype(eu_result) == CT_SOCKET;
            /* A `Socket ! E` (or `File ! E`) union: the ERROR half crosses
             * exactly as every other union's does (region copy below); the
             * OK half is a handle that MOVES — out of this task's pool into
             * a holder the future owns (velo_lang_socket_fulfill_moved),
             * published as {union, NULL region}, the same payload layout
             * the owner's read declares. The two halves are exclusive, so
             * the future carries a region OR a holder, never both. */
            cx_push(cg, seq, cx_indent(cg));
            cx_push(
                cg, seq,
                cx_text(cg, "if (!velo__t->velo__result.velo__is_err) {\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg,
                             "    struct { %s velo__v; velo_region_t "
                             "*velo__rgn; } velo__pl = { "
                             "velo__t->velo__result, NULL };\n",
                             eud));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg,
                             "    velo_lang_%s_fulfill_moved("
                             "velo__t->velo__future, %s, "
                             "velo__pl.velo__v.velo__ok, &velo__pl, "
                             "sizeof velo__pl);\n",
                             sock ? "socket" : "file",
                             sock ? "velo__sockets" : "velo__files"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "} else {\n"));
            cg->indent++;
            region_fulfill_open(cg, seq);
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_textf(cg, "%s velo__copy = ", eud));
            cx_push(cg, seq, cx_text(cg, "velo__t->velo__result;\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "velo__copy.velo__err = velo_cgproto_copy("
                                "velo_region_arena(velo__rgn), "
                                "velo__copy.velo__err);\n"));
            region_fulfill_close(cg, seq, eud);
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
            return seq;
        }
        region_fulfill_open(cg, seq);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_textf(cg, "%s velo__copy = ", eud));
        cx_push(cg, seq, cx_text(cg, "velo__t->velo__result;\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (velo__copy.velo__is_err) {\n"));
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "    velo__copy.velo__err = velo_cgproto_copy("
                            "velo_region_arena(velo__rgn), "
                            "velo__copy.velo__err);\n"));
        cx_push(cg, seq, cx_indent(cg));
        if (eu_ok_ctype(eu_result) == CT_STRING) {
            cx_push(cg, seq, cx_text(cg, "} else {\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "    velo__copy.velo__ok = velo_cgstr_dup("
                                "velo_region_arena(velo__rgn), "
                                "velo__copy.velo__ok);\n"));
            cx_push(cg, seq, cx_indent(cg));
        } else if (ct_is_cgproto(eu_ok_ctype(eu_result))) {
            /* A sum/protocol ok half: its obj lives in the child's arena,
             * copied as the bare sum/protocol RESULT arm above copies it. */
            cx_push(cg, seq, cx_text(cg, "} else {\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "    velo__copy.velo__ok = velo_cgproto_copy("
                                "velo_region_arena(velo__rgn), "
                                "velo__copy.velo__ok);\n"));
            cx_push(cg, seq, cx_indent(cg));
        } else if (type_crosses_by_aligned_copy(eu_ok_type(eu_result))) {
            /* An ARRAY/TENSOR ok half: its descriptor AND
             * its 64-aligned block live in the child's arena, freed right
             * after the join, so deep-copy both into the region with THE one
             * crossing copy — the bare-Array RESULT arm above, moved inside
             * the union's is_err guard. A view is materialized there, same as
             * everywhere else. The dtype is the compile-time constant the
             * descriptor does not carry. */
            const char *dt = cg_array_dtype_name(eu_ok_type(eu_result));
            if (dt == NULL) {
                cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                        "an Array ok half could not be named natively");
                return seq;
            }
            cx_push(cg, seq, cx_text(cg, "} else {\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_textf(cg,
                             "    velo__copy.velo__ok = velo_cgarray_copy("
                             "velo_region_arena(velo__rgn), VELO_DTYPE_%s, "
                             "velo__copy.velo__ok);\n",
                             dt));
            cx_push(cg, seq, cx_indent(cg));
        } else if (eu_ok_ctype(eu_result) == CT_STRUCT) {
            const struct velo_lang_type *ok_t = eu_ok_type(eu_result);
            const velo_ast_node_t *ok_sd = nominal_decl(ok_t);
            /* struct_is_extern_handle: an `@extern` handle ok half rides
             * the raw pointer untouched (same as a plain struct RESULT's
             * asymmetric handle case above) — no velo_cguser_<S>___I___copy is
             * ever emitted for one, so calling it here would name a
             * symbol nothing defines. */
            if (ok_sd != NULL && !struct_is_extern_handle(ok_sd)) {
                cx_push(cg, seq, cx_text(cg, "} else {\n"));
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq, cx_text(cg, "    velo__copy.velo__ok = "));
                cx_push(cg, seq,
                        cx_delegate2(cg, cx_emit_copy_cname, ok_sd->mod_id,
                                     ok_sd, NULL, ok_t, 0, NULL));
                cx_push(cg, seq,
                        cx_text(cg, "(velo_region_arena(velo__rgn), "
                                    "velo__copy.velo__ok);\n"));
                cx_push(cg, seq, cx_indent(cg));
            }
        } else if (cg_cross_classify(eu_ok_ctype(eu_result),
                                     eu_ok_type(eu_result)) ==
                   CG_CROSS_CONTAINER) {
            /* A List/Set/Dict ok half lives in the child's arena: re-mint it
             * into the region as the bare container RESULT arm does. */
            const struct velo_lang_type *ok_t = eu_ok_type(eu_result);
            bool copies = eu_ok_container_copies(cg, ok_t);
            assert(copies && "eu_cname_buf_impl admits only these");
            if (!copies) {
                cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                        "a container ok half has no region copy");
                return seq;
            }
            cg_ctype_t okct = eu_ok_ctype(eu_result);
            const velo_ast_node_t *es = container_elem_struct_of(ok_t);
            cx_push(cg, seq, cx_text(cg, "} else {\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "    velo__copy.velo__ok = "));
            if (es != NULL) {
                cx_push(cg, seq,
                        cx_delegate2(cg, cx_emit_user_name_pfx, es->mod_id, es,
                                     container_copy_pfx(okct), NULL, 0, NULL));
                cx_push(cg, seq,
                        cx_text(cg, VELO_MANGLE_JOINT_INTERNAL
                                "rec(velo_region_arena(velo__rgn), "
                                "velo__copy.velo__ok, "
                                "velo_cgdict_ii_new(velo_region_arena("
                                "velo__rgn), (const int64_t *)0, "
                                "(const int64_t *)0, 0));\n"));
            } else {
                const char *cdt = container_dup_dtype_name(ok_t);
                cx_push(cg, seq,
                        cx_text(cg, container_dup_fn(
                                        okct, container_elem_ctype_of(ok_t))));
                cx_push(cg, seq,
                        cx_text(cg, "(velo_region_arena(velo__rgn), "));
                if (cdt != NULL) {
                    cx_push(cg, seq, cx_textf(cg, "VELO_DTYPE_%s, ", cdt));
                }
                cx_push(cg, seq, cx_text(cg, "velo__copy.velo__ok);\n"));
            }
            cx_push(cg, seq, cx_indent(cg));
        } else if (eu_ok_ctype(eu_result) == CT_TUPLE) {
            /* A heterogeneous-TUPLE ok half: its str/struct
             * positions live in the child's arena exactly as the bare
             * (non-fallible) TUPLE result above does, so this reuses that
             * SAME per-shape `_copy` helper (str dup, a boundary-copyable
             * struct position's own velo_cguser_<S>___I___copy — both already
             * emitted by emit_native_tuple_typedefs) rather than open-coding
             * the halves a second time. eu_cname_buf's whitelist (this
             * function's own caller, above) already refused any shape
             * tup_cname_buf itself cannot token, so this call cannot fail
             * here. */
            char tun[CG_CNAME_BUF_MAX];
            if (!tup_cname_buf(cg, eu_ok_type(eu_result), tun, sizeof tun)) {
                cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                        "a fallible child's tuple ok half could not be named "
                        "natively");
                return seq;
            }
            const char *tud = cx_intern(cg, tun, (uint32_t)strlen(tun) + 1);
            cx_push(cg, seq, cx_text(cg, "} else {\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(
                cg, seq,
                cx_textf(
                    cg,
                    "    velo__copy.velo__ok = %s" VELO_MANGLE_JOINT_INTERNAL
                    "copy("
                    "velo_region_arena(velo__rgn), "
                    "velo__copy.velo__ok);\n",
                    tud));
            cx_push(cg, seq, cx_indent(cg));
        }
        cx_push(cg, seq, cx_text(cg, "}\n"));
        region_fulfill_close(cg, seq, eud);
        return seq;
    }
    if (tup_result != NULL) {
        /* A heterogeneous-tuple result: BY VALUE inside the payload (the
         * per-shape typedef), with str positions re-minted into the
         * child-owned region the owner adopts — the eu shape with the
         * per-shape _copy instead of open-coded halves. */
        char tun[CG_CNAME_BUF_MAX];
        if (!tup_cname_buf(cg, tup_result, tun, sizeof tun)) {
            cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                    "a child's tuple result could not be named natively");
            return seq;
        }
        /* strlen+1: the name feeds %s (see the await-park intern note). */
        const char *tud = cx_intern(cg, tun, (uint32_t)strlen(tun) + 1);
        region_fulfill_open(cg, seq);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "%s velo__copy = %s" VELO_MANGLE_JOINT_INTERNAL
                         "copy(velo_region_arena("
                         "velo__rgn), velo__t->velo__result);\n",
                         tud, tud));
        region_fulfill_close(cg, seq, tud);
        return seq;
    }
    if (moved_handle == CT_SOCKET || moved_handle == CT_FILE) {
        /* A `-> Socket` / `-> File` result: MOVED, not copied — the pool
         * slot leaves this task for a holder the future owns; the owner's
         * read adopts it (velo_lang_{socket,file}_adopt_moved). */
        bool sock = moved_handle == CT_SOCKET;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo_lang_%s_fulfill_moved(velo__t->velo__future, "
                         "%s, velo__t->velo__result, "
                         "&velo__t->velo__result, "
                         "sizeof velo__t->velo__result);\n",
                         sock ? "socket" : "file",
                         sock ? "velo__sockets" : "velo__files"));
        return seq;
    }
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, "velo_promise_fulfill(velo__t->velo__future, "
                        "&velo__t->velo__result,\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(
        cg, seq,
        cx_text(cg, "                     sizeof velo__t->velo__result);\n"));
    return seq;
}
