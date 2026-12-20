/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_export_internal.h
 * @brief C backend seam: the `--emit-lib` export surface.
 *
 * What codegen_export.c (the export gate, the names, the type closure and
 * emit_export_surface), codegen_export_convert.c (the mirrors and the in / out
 * converters) and codegen_export_wrap.c (the shape tables, the boot, the
 * wrappers and the generated header) share: the export element and type
 * closure records and the functions that cross between the three files. What
 * the rest of the backend calls (is_export_task, export_task_ok,
 * emit_export_surface) is declared in codegen_stmt_internal.h.
 */

#ifndef VELO_LANG_CODEGEN_EXPORT_INTERNAL_H
#define VELO_LANG_CODEGEN_EXPORT_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_internal.h"

/* The ELEMENT of a `List[T]` at the `@export` boundary: its C
 * category, the nominal declaration behind an enum / struct element — or the
 * SUM_DECL behind a sum element (S4, `ct == CT_SUM`) — and whether a string
 * element is a `bytes` (a distinct mirror tail, `<stem>_List_bytes`:
 * `List[str]` and `List[bytes]` are distinct velo types, so they are distinct
 * C types). `ct == CT_OTHER` means the checker admitted an element this
 * emitter cannot spell — the shared-predicate drift, reported by the caller
 * through cg_fail. Defined with the list spellings below (export_list_elem);
 * declared here for the gate's cross-check. */
typedef struct export_elem {
    cg_ctype_t ct;
    const velo_ast_node_t *decl;
    bool is_bytes;
} export_elem_t;

/* The directions an exported type is crossed in: as (or reached from) a
 * PARAMETER (the host's value comes IN), as (or reached from) a RETURN (the
 * body's value goes OUT), or both. */
#define EXPORT_DIR_IN 1u
#define EXPORT_DIR_OUT 2u

/* The exported TYPE CLOSURE: for every top-level declaration of the merged
 * program (by its index in cg->prog->items), the EXPORT_DIR_* bits it is
 * crossed in — zero for a declaration no export reaches. Indexed by program
 * position so every emission loop below walks the program in DECLARATION
 * ORDER, which is what keeps the header byte-deterministic. */
/* One DISTINCT list element kind the closure reaches, with the
 * directions it is crossed in: one mirror `struct <stem>_List_<T>` and one
 * converter per direction are emitted for it. */
typedef struct export_list {
    export_elem_t elem;
    uint8_t dirs;
} export_list_t;

typedef struct export_types {
    uint8_t *dirs;
    size_t count;
    /* The list table, in FIRST-REACHED order — a deterministic walk (exports in
     * program order, each one's parameters then its return, a struct's fields
     * in order), which is all the header's byte-determinism needs. */
    export_list_t *lists;
    size_t nlists;
    size_t lists_cap;
} export_types_t;

/* Defined in codegen_export.c. */
bool export_elem_mapped(const export_elem_t *e);
cx_node_t *cx_export_cname(cg_t *cg, const velo_ast_node_t *task);
const velo_ast_node_t *export_param_decl(const cg_t *cg,
                                         const velo_ast_node_t *p);
const velo_ast_node_t *export_ret_decl(const cg_t *cg,
                                       const velo_ast_node_t *task);
const struct velo_lang_type *export_param_type(const velo_ast_node_t *p);
cx_node_t *cx_export_mirror_tail(cg_t *cg, const velo_ast_node_t *decl);
cx_node_t *cx_export_mirror_name(cg_t *cg, const velo_ast_node_t *decl);
cx_node_t *cx_export_helper_name(cg_t *cg, const char *what,
                                 const velo_ast_node_t *decl);
cx_node_t *cx_export_in_str_name(cg_t *cg);
cx_node_t *cx_export_sum_tag_name(cg_t *cg, const velo_ast_node_t *sumdecl);
cx_node_t *cx_export_sum_tag_const(cg_t *cg, const velo_ast_node_t *sumdecl,
                                   const velo_ast_node_t *v);
const velo_ast_node_t *
export_sum_variant(const cg_t *cg, const velo_ast_node_t *sumdecl, size_t i);
export_elem_t export_list_elem(const struct velo_lang_type *lt);
cx_node_t *cx_export_elem_tail(cg_t *cg, const export_elem_t *e);
cx_node_t *cx_export_list_name(cg_t *cg, const export_elem_t *e);
cx_node_t *cx_export_list_helper_name(cg_t *cg, const char *what,
                                      const export_elem_t *e);
cx_node_t *cx_export_elem_type(cg_t *cg, const export_elem_t *e);
cx_node_t *cx_export_mirror_type(cg_t *cg, const velo_ast_node_t *task,
                                 cg_ctype_t ct, const velo_ast_node_t *decl,
                                 const struct velo_lang_type *lt, bool param);
const char *cx_export_type_sep(cg_ctype_t ct);
bool export_ct_byref(cg_ctype_t ct);
bool export_sig_has_byref(cg_t *cg, const velo_ast_node_t *task);
void cx_export_refuse(cg_t *cg, cx_node_t *seq, cg_ctype_t ret,
                      cx_node_t *cond);
cx_node_t *cx_export_params(cg_t *cg, const velo_ast_node_t *task);
bool export_types_any(const export_types_t *et);
bool export_types_any_sum(const cg_t *cg, const export_types_t *et);
bool export_types_need_in_str(const cg_t *cg, const export_types_t *et);

/* Defined in codegen_export_convert.c. */
bool export_field_is_bool(const velo_ast_node_t *f);
void emit_export_mirrors(cg_t *cg, const export_types_t *et);
void emit_export_converters(cg_t *cg, const export_types_t *et);

/* Defined in codegen_export_wrap.c. */
void emit_export_shape_tables(cg_t *cg, const export_types_t *et);
void emit_export_boot(cg_t *cg);
void emit_export_wrapper(cg_t *cg, const velo_ast_node_t *task);
void emit_export_header(cg_t *cg, const export_types_t *et);

#endif /* VELO_LANG_CODEGEN_EXPORT_INTERNAL_H */
