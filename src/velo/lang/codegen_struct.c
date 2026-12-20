/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_struct.c
 * @brief C backend, struct declarations: enums, structs, copies and dispatch
 * helpers.
 *
 * Enum / struct declaration emission: enum definitions, the @extern handle and
 * size pins, struct definitions and constructors, the boundary deep copies
 * (flat, map-threaded, graph), container copies, protocol dispatch helpers and
 * the fault-site table. Split out of codegen_stmt.c; see that file's header for
 * the family. Its siblings: codegen_struct_keyed.c (struct-keyed set / dict
 * helpers, derived operations), codegen_struct_closure.c (function types and
 * closures) and codegen_struct_proto.c (sum and protocol-list copies). What one
 * of them calls from another is declared in codegen_stmt_internal.h.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/lang/ast.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/extern_ffi.h" /* fixed-width field classification */
#include "velo/lang/faultmsg.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_INTERNAL */
#include "velo/lang/meta.h"
#include "velo/lang/value.h"

/* `enum velo_user_<Name> { velo_user_<Name>___S___<M> = <v>, … };` — one native
 * C enum per declaration, each member a namespaced constant with its explicit
 * value (the checker baked the auto-numbered/explicit int into the member
 * IDENT's aux). */
void
emit_native_enum_def(cg_t *cg, uint16_t mod, const velo_ast_node_t *edecl)
{
    (void)mod;
    /* What the author wrote about the enum, above the enum it describes. */
    emit_doc_comment(cg, edecl->doc, edecl->doc_len);
    cx_node_t *seq = cx_seq(cg);
    if (velo_ast_enum_wide_member(edecl) != NULL) {
        /* a member past the C `int` range cannot be a C enum
         * constant (C11 6.7.2.2), and a GNU extension would not be ISO C. The
         * enum is plain int64_t storage (emit_native_type) and each member an
         * `int64_t` constant macro -- usable in a case label or a static
         * initializer, unlike a `static const`. */
        for (size_t i = 0; i < edecl->items.count; i++) {
            const velo_ast_node_t *m = edecl->items.items[i];
            cx_push(cg, seq, cx_text(cg, "#define "));
            cx_push(cg, seq,
                    cx_member_cname(cg, cg->user_prefix, 0, edecl, m->text,
                                    m->text_len));
            if (m->ival == INT64_MIN) {
                cx_push(
                    cg, seq,
                    cx_text(cg, " ((int64_t)(-9223372036854775807 - 1))\n"));
            } else {
                cx_push(cg, seq,
                        cx_textf(cg, " ((int64_t)%lld)\n", (long long)m->ival));
            }
        }
        cx_push(cg, seq, cx_text(cg, "\n"));
        cx_write(cg, seq);
        return;
    }
    cx_push(cg, seq, cx_text(cg, "enum "));
    cx_push(cg, seq, cx_delegate(cg, cx_emit_enum_cname, 0, edecl));
    cx_push(cg, seq, cx_text(cg, " {\n"));
    for (size_t i = 0; i < edecl->items.count; i++) {
        const velo_ast_node_t *m = edecl->items.items[i];
        cx_push(cg, seq, cx_text(cg, "    "));
        cx_push(cg, seq,
                cx_member_cname(cg, cg->user_prefix, 0, edecl, m->text,
                                m->text_len));
        cx_push(cg, seq, cx_textf(cg, " = %d", (int)m->ival));
        if (i + 1 < edecl->items.count) {
            cx_push(cg, seq, cx_text(cg, ","));
        }
        cx_push(cg, seq, cx_text(cg, "\n"));
    }
    cx_push(cg, seq, cx_text(cg, "};\n\n"));
    cx_write(cg, seq);
}

/* One compile-time guard per opaque `@extern` handle struct, proving its
 * `name=` spells a C POINTER type.
 *
 * velo passes a handle as an opaque pointer and never dereferences it — the VM
 * as a `void *` through libffi, this backend as the `name=` type verbatim — so
 * `name=` has to BE a pointer type: either a header's pointer typedef
 * (`typedef struct velo_test_meta *MetaHandle`) or an explicit one
 * (`name="sqlite3 *"`, `name="FILE *"`). Only a C compiler knows which a given
 * header typedef is, so the check cannot live in the checker; it is emitted
 * INTO the generated C, where a by-value `name=` becomes a named error against
 * the velo declaration instead of an opaque one deep inside a marshalling
 * wrapper (measured: `name="FILE"` reports `parameter 2 ('velo__a0') has
 * incomplete type` inside velo_extwrap_fputs, naming neither the handle nor
 * the rule it broke).
 *
 * The guard is a C99 INLINE definition with no `static` and no `extern`, so it
 * emits no symbol and units binding the same handle name cannot collide. Every
 * declaration must say `inline`: without it the definition is external and
 * emits a symbol. It is `inline`, not `static`, because an uncalled `static` or
 * `static inline` function trips clang's `-Wunused-function`; and a function,
 * not a `sizeof` typedef, because a side-effecting `sizeof` operand trips
 * clang's `-Wunevaluated-expression` and a compiler names the failing function.
 *
 * `const void *`, so a `const`-qualified handle (`name="const char *"`) is
 * ADMITTED — it is a pointer, and it is what velo passes. A plain `void *`
 * rejected it for discarding the qualifier, which contradicted the rule this
 * guard exists to state.
 *
 * How fatal each rejection is, MEASURED rather than assumed — the shape of the
 * `name=` decides, not one blanket claim:
 *   - a by-value struct / an incomplete type / a non-scalar: a hard error on
 *     every toolchain (incompatible types, or an incomplete parameter type);
 *   - an INTEGER type (the silent case — pointer-sized, so the emitted C used
 *     to compile clean while libffi passed a pointer): the `-Wint-conversion`
 *     class, fatal under the parity flags' `-Werror` and by default on
 *     gcc >= 14 / clang >= 15, a loud warning on older toolchains.
 *     `-pedantic-errors` does NOT promote it, so do not claim that it does.
 * A FUNCTION-pointer `name=` is refused too (ISO C forbids `void *` <-> a
 * function pointer), which is stricter than the VM — a documented corner, not a
 * shape any binding here wants. */
void
emit_extern_handle_pins(cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind != VELO_AST_STRUCT_DECL || !d->flag) {
            continue;
        }
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq,
                cx_text(cg, "/* an '@extern' handle names a C OBJECT-POINTER "
                            "type */\ninline void\n"));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, d->mod_id, d,
                             "velo_cghandle_ptr_", NULL, 0, NULL));
        cx_push(cg, seq, cx_text(cg, "("));
        cx_push(cg, seq, lower_extern_handle_cname(cg, d));
        cx_push(cg, seq, cx_text(cg, " velo__h);\ninline void\n"));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, d->mod_id, d,
                             "velo_cghandle_ptr_", NULL, 0, NULL));
        cx_push(cg, seq, cx_text(cg, "("));
        cx_push(cg, seq, lower_extern_handle_cname(cg, d));
        cx_push(cg, seq,
                cx_text(cg, " velo__h)\n{\n    const void *velo__p = "
                            "velo__h;\n    (void)velo__p;\n}\n\n"));
        cx_write(cg, seq);
        /* A handle VIEW (a bodied handle): one read accessor per field.
         * Member access is by the REAL C member name (the field name, by
         * the transparent-struct contract), so the C compiler checks the
         * name and the width — the VM's offset model has no such judge,
         * which is why parity over a view IS its layout check. A None
         * handle faults first-wins and yields the field's zero, matching
         * the VM's raise. */
        for (size_t f = 0; f < d->items.count; f++) {
            const velo_ast_node_t *field = d->items.items[f];
            velo_extern_ctype_t fk =
                (velo_extern_ctype_t)cg_extern_view_field_kind(d, f);
            bool fstr = fk == VELO_EXTERN_STR;
            bool ffloat = velo_lang_extern_ctype_is_float(fk);
            cx_node_t *vs = cx_seq(cg);
            cx_push(cg, vs, cx_gc_begin(cg)); /* an unread accessor drops */
            cx_push(cg, vs,
                    cx_text(cg, fstr     ? "static inline struct velo_cgstr *\n"
                                : ffloat ? "static inline double\n"
                                         : "static inline int64_t\n"));
            /* cx_member_cname, never a hand-rolled "_" joint: struct A_b
             * field c and struct A field b_c would otherwise mint the SAME
             * C name (the mangle-joint class, review-planted here). */
            cx_push(cg, vs,
                    cx_member_cname(cg, "velo_cgview_", d->mod_id, d,
                                    field->text, field->text_len));
            cx_push(cg, vs, cx_text(cg, "("));
            if (fstr) {
                cx_push(cg, vs, cx_text(cg, "velo_arena_t *velo__arena, "));
            }
            cx_push(cg, vs, lower_extern_handle_cname(cg, d));
            cx_push(cg, vs,
                    cx_text(cg, " velo__h, velo_error_code_t *velo__err)\n"
                                "{\n    if (velo__h == NULL) {\n"
                                "        velo_cgfault_kind(velo__err, "
                                "VELO_LANG_FAULT_EXTERN_VIEW_NONE_HANDLE);\n"));
            if (fstr) {
                /* velo_cg_extern_str, NOT velo_cgstr_lit: the lit form
                 * ALIASES its bytes, and the pointee here is C-owned memory
                 * a later call may free (GError after g_error_free) or
                 * overwrite (getpwuid's static buffer) — a review-planted
                 * use-after-free behind a fully green ladder. The boundary
                 * helper copies into the arena, maps NULL to "", and takes
                 * `const void *` so a `const unsigned char *` member does
                 * not trip -Wpointer-sign (fatal in the parity cflags).
                 * Pinned by tests/system/scripts/extern_view_copy.velo. */
                cx_push(cg, vs,
                        cx_text(cg,
                                "        return velo_cg_extern_str("
                                "velo__arena, \"\");\n    }\n"
                                "    return velo_cg_extern_str(velo__arena, "
                                "velo__h->"));
                cx_push(cg, vs, cx_text_n(cg, field->text, field->text_len));
                cx_push(cg, vs, cx_text(cg, ");\n}\n\n"));
            } else {
                cx_push(cg, vs,
                        cx_text(cg, ffloat ? "        return 0.0;\n    }\n"
                                             "    return (double)velo__h->"
                                           : "        return 0;\n    }\n"
                                             "    return (int64_t)velo__h->"));
                cx_push(cg, vs, cx_text_n(cg, field->text, field->text_len));
                cx_push(cg, vs, cx_text(cg, ";\n}\n\n"));
            }
            cx_push(cg, vs, cx_gc_end(cg));
            cx_write(cg, vs);
        }
    }
}

/* The receipts a folded `@sizeof` left on the program: one `_Static_assert`
 * per STRUCT or ENUM whose size the CHECKER answered for
 * (velo_ast_node_t.size_pins) — the two whose width it GUESSES, a struct's from
 * a modelled field layout and an enum's because C leaves an enumerated type's
 * width implementation-defined (`-fshort-enums` makes a small one 1 byte).
 *
 * `@sizeof` is folded in the front end so both backends carry the same number,
 * which means the number comes from a MODEL of what this emitter lowers a
 * struct to — and the real layout belongs to whichever C compiler compiles
 * this output. These assertions are what make that safe: on a target where the
 * model is wrong the generated C FAILS TO COMPILE, naming the struct, instead
 * of running with a wrong constant baked into it. It is also the anti-drift
 * device for the model itself: change how a field is lowered here without
 * teaching the checker, and every program that took that struct's size stops
 * compiling.
 *
 * Emitted after the struct definitions (the type must be complete) and only
 * for a struct this program actually defines — a pin naming a struct that
 * emits nothing has nothing to assert about. */
void
emit_size_pins(cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->nsize_pins; i++) {
        const velo_ast_node_t *d = cg->prog->size_pins[i].decl;
        if (d == NULL) {
            continue;
        }
        const bool is_enum = d->kind == VELO_AST_ENUM_DECL;
        if (is_enum && velo_ast_enum_wide_member(d) != NULL) {
            continue; /* int64_t storage: nothing target-defined to pin */
        }
        if (!is_enum && (d->kind != VELO_AST_STRUCT_DECL || decl_is_extern(d) ||
                         struct_emits_nothing(cg, d))) {
            continue;
        }
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq,
                cx_text(cg, is_enum ? "_Static_assert(sizeof(enum "
                                    : "_Static_assert(sizeof(struct "));
        if (is_enum) {
            cx_push(cg, seq, cx_delegate(cg, cx_emit_enum_cname, 0, d));
        } else {
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_struct_cname, d->mod_id, d, NULL,
                                 NULL, 0, NULL));
        }
        cx_push(cg, seq,
                cx_textf(cg, ") == %lld,\n               \"@sizeof(",
                         (long long)cg->prog->size_pins[i].bytes));
        cx_push(cg, seq, cx_text_n(cg, d->text, d->text_len));
        cx_push(cg, seq, cx_text(cg, ") disagrees with this target\");\n\n"));
        cx_write(cg, seq);
    }
}

/* The `@align[N]` a struct asks for, or 0 for none. A malformed one cannot
 * reach here — the checker this backend re-runs rejects it — so a failure to
 * read one is simply "no alignment". */
uint32_t
struct_requested_align(const velo_ast_node_t *sdecl)
{
    uint32_t n = 0;
    velo_lang_eval_diag_t d = {0};
    (void)velo_lang_meta_align(sdecl, &n, &d);
    return n;
}

/* The allocation that MINTS one instance of @p sdecl into the current arena —
 * the plain bump, or the ALIGNED bump when the struct carries an `@align[N]`.
 *
 * ONE spelling, because three sites mint an instance: the constructor
 * (emit_native_ctor_one) and BOTH boundary deep-copies (the flat
 * velo_cguser_<S>___I___copy and the map-threaded __rec worker). A copy that
 * kept the plain bump would hand a spawned child, or an awaited result, an
 * instance the struct's own `_Alignas` says is impossible — the alignment would
 * hold for values built here and silently not for values that crossed a task
 * boundary, which is the hardest shape of this bug to ever see. */
cx_node_t *
cx_struct_alloc(cg_t *cg, const velo_ast_node_t *sdecl, const char *arena)
{
    /* CHECKED: an arena that cannot grow yields NULL, not a write
     * through it. NULL is already this backend's None,
     * and every field read is None-guarded, so returning it here needs no new
     * vocabulary — velo_cgalloc has latched the OOM, and the enclosing
     * statement's fault edge ends the task before the None is ever observed.
     *
     * @p arena is the C expression of the arena to mint INTO: `velo__arena`
     * at every internal site, the CALLER's result arena in an `@export`
     * out-converter — a fourth minting site, and the one that
     * made the arena a parameter rather than a spelling. */
    uint32_t align = struct_requested_align(sdecl);
    if (align == 0) {
        return cx_textf(cg,
                        " *velo__o = velo_cgalloc(%s, sizeof "
                        "*velo__o);\n"
                        "    if (velo__o == NULL) {\n"
                        "        return NULL;\n"
                        "    }\n",
                        arena);
    }
    return cx_textf(cg,
                    " *velo__o = velo_cgalloc_aligned(%s, sizeof "
                    "*velo__o, %u);\n"
                    "    if (velo__o == NULL) {\n"
                    "        return NULL;\n"
                    "    }\n",
                    arena, align);
}

/* `struct velo_user_<Name>[__…] { <ftype> <fname>; … };` — one native C struct
 * for the given instantiation @p inst (NULL for a non-generic struct), fields
 * in declaration order (so a positional construction fills them in order). A
 * struct-typed field is itself a by-pointer member.
 *
 * A FIELD-LESS struct is legal in the language — a methods-only stateless
 * value, or a doc-only unit type (the payload-free variant of a sum type). It
 * must still get a member here, for two reasons. An empty member list is a GNU
 * extension ISO C rejects. And — the load-bearing one — a zero-sized struct
 * makes the arena hand out the SAME pointer for two allocations, so two
 * distinct values alias: struct `==` is REFERENCE equality, and it would answer
 * true natively where the interpreters answer false. The placeholder member
 * buys back the identity the language guarantees. */
static void
emit_native_struct_def_one(cg_t *cg, uint16_t mod, const velo_ast_node_t *sdecl,
                           const struct velo_lang_type *inst)
{
    /* A field whose type contains one of this struct's type parameters
     * (`inner: Box[T]`) resolves that parameter only under an active
     * substitution — see struct_inst_subst. Set it around the field types
     * (BUILD and WRITE both run inside the window), and restore, so the rest
     * of emission is unaffected. */
    struct tsubst_entry sub[2];
    int nsub = struct_inst_subst(sdecl, inst, sub);
    tsubst_saved_t save = tsubst_bind(sub, nsub);

    /* What the author wrote about the struct, above the struct it describes. */
    emit_doc_comment(cg, sdecl->doc, sdecl->doc_len);
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, inst, 0,
                         NULL));
    cx_push(cg, seq, cx_text(cg, " {\n"));
    /* `@align[N]` rides the FIRST member. C11 has no way to write `_Alignas` on
     * a struct TYPE, but a struct's alignment is the strictest of its members'
     * — so over-aligning member zero raises the whole record's, and rounds its
     * size up to match, which is exactly what was asked for. It sits on member
     * zero rather than any other because that one is at offset 0 either way, so
     * the request cannot move a field. */
    const uint32_t want_align = struct_requested_align(sdecl);
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        cx_push(cg, seq, cx_text(cg, "    "));
        if (i == 0 && want_align != 0) {
            cx_push(cg, seq, cx_textf(cg, "_Alignas(%u) ", want_align));
        }
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_native_type, mod,
                             field_struct(cg, sdecl, inst, f), NULL,
                             field_type(sdecl, inst, f),
                             (int)field_ctype(cg, sdecl, inst, f), NULL));
        cx_push(cg, seq, cx_ident(cg, f->text, f->text_len));
        cx_push(cg, seq, cx_text(cg, ";\n"));
    }
    if (sdecl->items.count == 0) {
        cx_push(cg, seq, cx_text(cg, "    "));
        if (want_align != 0) {
            cx_push(cg, seq, cx_textf(cg, "_Alignas(%u) ", want_align));
        }
        cx_push(cg, seq,
                cx_text(cg,
                        "char velo__unit; /* no fields: ISO C needs a "
                        "member, and a distinct\n                        "
                        "address is what gives the value its identity */\n"));
    }
    cx_push(cg, seq, cx_text(cg, "};\n"));
    /* The receipt, for the same reason `@sizeof` leaves one: the request is
     * granted by the C compiler, not by us, so a target that does not grant it
     * must FAIL TO COMPILE rather than hand out under-aligned instances. */
    if (want_align != 0) {
        cx_push(cg, seq, cx_text(cg, "_Static_assert(_Alignof(struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, inst,
                             0, NULL));
        /* The message names the NUMBER as well as the struct: the surface
         * spelling is `@align[64]`, and the number is what a reader who hits
         * this assertion has to weigh against their target. */
        cx_push(cg, seq,
                cx_textf(cg, ") == %u,\n               \"@align[%u] on ",
                         want_align, want_align));
        cx_push(cg, seq, cx_text_n(cg, sdecl->text, sdecl->text_len));
        cx_push(cg, seq, cx_text(cg, " was not granted by this target\");\n"));
    }
    cx_push(cg, seq, cx_text(cg, "\n"));
    cx_write(cg, seq);
    tsubst_restore(save);
}

/* The constructor for one instantiation:
 * `velo_new_<Name>[__…](velo_arena_t *, <ftype> <fname>, …)` that arena-
 * allocates the struct and stores each positional field. Emitted static. */
static void
emit_native_ctor_one(cg_t *cg, uint16_t mod, const velo_ast_node_t *sdecl,
                     const struct velo_lang_type *inst)
{
    /* The parameter types are the field types (a field whose type contains a
     * parameter needs the same active substitution as the definition above);
     * the tree is written inside the window. */
    struct tsubst_entry sub[2];
    int nsub = struct_inst_subst(sdecl, inst, sub);
    tsubst_saved_t save = tsubst_bind(sub, nsub);

    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "static struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, inst, 0,
                         NULL));
    cx_push(cg, seq, cx_text(cg, " *\n"));
    cx_push(
        cg, seq,
        cx_delegate2(cg, cx_emit_ctor_cname, mod, sdecl, NULL, inst, 0, NULL));
    cx_push(cg, seq, cx_text(cg, "(velo_arena_t *velo__arena"));
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_native_type, mod,
                             field_struct(cg, sdecl, inst, f), NULL,
                             field_type(sdecl, inst, f),
                             (int)field_ctype(cg, sdecl, inst, f), NULL));
        cx_push(cg, seq, cx_ident(cg, f->text, f->text_len));
    }
    cx_push(cg, seq, cx_text(cg, ")\n{\n"));
    cx_push(cg, seq, cx_text(cg, "    struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, inst, 0,
                         NULL));
    cx_push(cg, seq, cx_struct_alloc(cg, sdecl, "velo__arena"));
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        cx_push(cg, seq, cx_text(cg, "    velo__o->"));
        cx_push(cg, seq, cx_ident(cg, f->text, f->text_len));
        cx_push(cg, seq, cx_text(cg, " = "));
        cx_push(cg, seq, cx_ident(cg, f->text, f->text_len));
        cx_push(cg, seq, cx_text(cg, ";\n"));
    }
    if (sdecl->items.count == 0) {
        /* The arena bump-allocates without zeroing, so the placeholder member
         * of a field-less struct would otherwise be indeterminate — harmless
         * while every user struct is handled by pointer, but a trap for
         * anything that later byte-copies or hashes one. */
        cx_push(cg, seq, cx_text(cg, "    velo__o->velo__unit = 0;\n"));
    }
    cx_push(cg, seq, cx_text(cg, "    return velo__o;\n}\n\n"));
    cx_write(cg, seq);
    tsubst_restore(save);
}

/* Emit a struct's native C definition(s): one per distinct instantiation when
 * it is a multiply-instantiated generic (monomorphized, mangled names), else a
 * single definition. */
void
emit_native_struct_def(cg_t *cg, uint16_t mod, const velo_ast_node_t *sdecl)
{
    if (struct_is_multi(cg, sdecl)) {
        const struct velo_lang_type *insts[VELO_CG_MAX_INSTS];
        int count = collect_struct_insts(cg, sdecl, insts);
        for (int k = 0; k < count; k++) {
            emit_native_struct_def_one(cg, mod, sdecl, insts[k]);
        }
    } else {
        emit_native_struct_def_one(cg, mod, sdecl,
                                   struct_single_inst(cg, sdecl));
    }
}

void
emit_native_ctor(cg_t *cg, uint16_t mod, const velo_ast_node_t *sdecl)
{
    if (struct_is_multi(cg, sdecl)) {
        const struct velo_lang_type *insts[VELO_CG_MAX_INSTS];
        int count = collect_struct_insts(cg, sdecl, insts);
        for (int k = 0; k < count; k++) {
            emit_native_ctor_one(cg, mod, sdecl, insts[k]);
        }
    } else {
        emit_native_ctor_one(cg, mod, sdecl, struct_single_inst(cg, sdecl));
    }
}

/* The boundary deep-copy `velo_cguser_<Name>___I___copy(velo_arena_t *, const
 * struct velo_user_<Name> *src)` arena-allocates a fresh struct so a spawned
 * child (or an awaited result) owns a private copy in its own arena rather than
 * a borrow that dangles when the source arena is freed. NULL-safe; emitted
 * static, only for a struct struct_decl_boundary_copyable admits; non-generic
 * only.
 *
 * Two shapes (emit_native_struct_copy_one dispatches on struct_is_graph_node):
 * an ISOLATED struct (no struct edges) gets the FLAT copy — one level, no map.
 * A GRAPH-node struct (has, or is the type of, a struct field) gets the
 * cycle/sharing-safe MAP-THREADED copy: a wrapper seeds a src->copy map and a
 * __rec worker records the copy before recursing, so a cyclic/shared node
 * copies exactly once (matching the VM, which shares the object). Scalar fields
 * are flat, string / set / dict / list fields deep-copied via velo_cg*_dup.
 *
 * LIMITATION: the __rec worker is RECURSIVE C — one frame per node along a
 * same-type chain — so a very deep graph (a ~100k+-node linked list, which the
 * 64-distinct-TYPE gate cap does not bound) can overflow the C stack, where the
 * VM (which shares the object, no copy) succeeds. The fix is the explicit-stack
 * iterative walk @derive[iter] uses (synthesize_iter_method) — a follow-up. */
/* Emit the per-field copies (into an already-declared `velo__o`, from
 * `velo__src`): each field through the copy generator's per-value copy
 * (cg_copy_value_push), threading the shared src->copy map `velo__seen` when
 * @p threaded -- only a graph node's worker sets it; a flat struct holds
 * scalars and strs alone (struct_is_graph_node). A field copied through a
 * minted helper has it defined ahead of the body (cg_copy_value_define). */
static void
emit_native_struct_copy_fields(cg_t *cg, cx_node_t *seq,
                               const velo_ast_node_t *sdecl,
                               const struct velo_lang_type *inst, bool threaded)
{
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        const struct velo_lang_type *ft = field_type(sdecl, inst, f);
        cg_copy_value_define(cg, ft);
        cx_push(cg, seq, cx_text(cg, "    velo__o->"));
        cx_push(cg, seq, cx_ident(cg, f->text, f->text_len));
        cx_push(cg, seq, cx_text(cg, " = "));
        cg_copy_value_push(cg, seq, ft, field_ctype(cg, sdecl, inst, f),
                           "velo__src->", f->text, f->text_len, threaded);
        cx_push(cg, seq, cx_text(cg, ";\n"));
    }
    if (sdecl->items.count == 0) {
        cx_push(cg, seq, cx_text(cg, "    velo__o->velo__unit = 0;\n"));
    }
}

/* The FLAT copy for an isolated (non-graph) struct — the whole reachable value
 * is a single node with no struct edges, so a one-level deep copy is faithful
 * and needs no visited map. */
static void
emit_native_struct_copy_flat(cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *sdecl,
                             const struct velo_lang_type *inst)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "static struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, inst, 0,
                         NULL));
    cx_push(cg, seq, cx_text(cg, " *\n"));
    cx_push(
        cg, seq,
        cx_delegate2(cg, cx_emit_copy_cname, mod, sdecl, NULL, inst, 0, NULL));
    cx_push(cg, seq, cx_text(cg, "(velo_arena_t *velo__arena, const struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, inst, 0,
                         NULL));
    cx_push(cg, seq, cx_text(cg, " *velo__src)\n{\n"));
    cx_push(cg, seq,
            cx_text(cg, "    if (velo__src == NULL) {\n        return NULL;\n"
                        "    }\n"));
    cx_push(cg, seq, cx_text(cg, "    struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, inst, 0,
                         NULL));
    cx_push(cg, seq, cx_struct_alloc(cg, sdecl, "velo__arena"));
    emit_native_struct_copy_fields(cg, seq, sdecl, inst, false);
    cx_push(cg, seq, cx_text(cg, "    return velo__o;\n}\n\n"));
    cx_write(cg, seq);
}

/* The forward declaration of a graph node's __rec worker — emitted for every
 * graph node before any body, so mutually-recursive workers (A <-> B) can call
 * each other. */
void
emit_native_struct_copy_rec_proto(cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *sdecl,
                                  const struct velo_lang_type *inst)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "static struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, inst, 0,
                         NULL));
    cx_push(cg, seq, cx_text(cg, " *"));
    cx_push(
        cg, seq,
        cx_delegate2(cg, cx_emit_copy_cname, mod, sdecl, NULL, inst, 0, NULL));
    cx_push(cg, seq,
            cx_text(cg, VELO_MANGLE_JOINT_INTERNAL
                    "rec(velo_arena_t *, const struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, inst, 0,
                         NULL));
    cx_push(cg, seq, cx_text(cg, " *, velo_cgdict_ii *);\n"));
    cx_write(cg, seq);
}

/* The cycle/sharing-safe copy for a GRAPH-node struct: a public wrapper
 * `velo_cguser_<T>___I___copy(arena, src)` that seeds an empty src->copy map,
 * plus a `velo_cguser_<T>___I___copy[___I___rec](arena, src, seen)` worker that
 * records src->copy BEFORE copying fields (so a back-edge finds the in-progress
 * copy and the cycle terminates) and shares a node reached by two paths. The
 * map is keyed by id() = (int64_t)(uintptr_t)src, matching the VM's identity,
 * and lives in the destination arena. */
static void
emit_native_struct_copy_graph(cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *sdecl,
                              const struct velo_lang_type *inst)
{
    cx_node_t *seq = cx_seq(cg);
    /* Wrapper. */
    cx_push(cg, seq, cx_text(cg, "static struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, inst, 0,
                         NULL));
    cx_push(cg, seq, cx_text(cg, " *\n"));
    cx_push(
        cg, seq,
        cx_delegate2(cg, cx_emit_copy_cname, mod, sdecl, NULL, inst, 0, NULL));
    cx_push(cg, seq, cx_text(cg, "(velo_arena_t *velo__arena, const struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, inst, 0,
                         NULL));
    cx_push(cg, seq, cx_text(cg, " *velo__src)\n{\n"));
    cx_push(cg, seq,
            cx_text(cg, "    velo_cgdict_ii *velo__seen = velo_cgdict_ii_new("
                        "velo__arena, (const int64_t *)0, (const int64_t *)0, "
                        "0);\n"));
    cx_push(cg, seq, cx_text(cg, "    return "));
    cx_push(
        cg, seq,
        cx_delegate2(cg, cx_emit_copy_cname, mod, sdecl, NULL, inst, 0, NULL));
    cx_push(cg, seq,
            cx_text(cg, VELO_MANGLE_JOINT_INTERNAL
                    "rec(velo__arena, velo__src, velo__seen);\n}\n\n"));

    /* Worker. */
    cx_push(cg, seq, cx_text(cg, "static struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, inst, 0,
                         NULL));
    cx_push(cg, seq, cx_text(cg, " *\n"));
    cx_push(
        cg, seq,
        cx_delegate2(cg, cx_emit_copy_cname, mod, sdecl, NULL, inst, 0, NULL));
    cx_push(cg, seq,
            cx_text(cg, VELO_MANGLE_JOINT_INTERNAL
                    "rec(velo_arena_t *velo__arena, const struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, inst, 0,
                         NULL));
    cx_push(cg, seq,
            cx_text(cg, " *velo__src, velo_cgdict_ii *velo__seen)\n{\n"));
    cx_push(cg, seq,
            cx_text(cg, "    if (velo__src == NULL) {\n        return NULL;\n"
                        "    }\n"));
    cx_push(cg, seq, cx_text(cg, "    struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, inst, 0,
                         NULL));
    cx_push(cg, seq,
            cx_text(cg, " *velo__hit = velo_cgseen_get(velo__seen, "
                        "velo__src);\n"
                        "    if (velo__hit != NULL) {\n"
                        "        return velo__hit;\n    }\n"));
    cx_push(cg, seq, cx_text(cg, "    struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, inst, 0,
                         NULL));
    cx_push(cg, seq, cx_struct_alloc(cg, sdecl, "velo__arena"));
    cx_push(cg, seq,
            cx_text(cg, "    (void)velo_cgseen_put(velo__arena, velo__seen, "
                        "velo__src, velo__o);\n"));
    emit_native_struct_copy_fields(cg, seq, sdecl, inst, true);
    cx_push(cg, seq, cx_text(cg, "    return velo__o;\n}\n\n"));
    cx_write(cg, seq);
}

static void
emit_native_struct_copy_one(cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *sdecl,
                            const struct velo_lang_type *inst)
{
    /* Bind the struct's type parameters (T -> Point) for the decision + the
     * body, as emit_native_struct_def_one does. A generic's GRAPH-ness varies
     * by instantiation (Box[int] flat vs Box[Point] a graph), and
     * struct_is_graph_node reads the field types — which resolve only under the
     * substitution; so this call, the rec-proto loop, and program_has_struct_
     * graph_copy all bind the same g_tsubst and agree. Inside the body a field
     * whose type contains a parameter (a self-reference `next: Node[T]`) also
     * mangles its own copy fn's suffix through g_tsubst. */
    struct tsubst_entry sub[2];
    int nsub = struct_inst_subst(sdecl, inst, sub);
    tsubst_saved_t save = tsubst_bind(sub, nsub);
    if (struct_is_graph_node(cg, sdecl)) {
        emit_native_struct_copy_graph(cg, mod, sdecl, inst);
    } else {
        emit_native_struct_copy_flat(cg, mod, sdecl, inst);
    }
    tsubst_restore(save);
}

void
emit_native_struct_copy(cg_t *cg, uint16_t mod, const velo_ast_node_t *sdecl)
{
    /* One copy fn per instantiation for a MULTIPLY-instantiated generic (each
     * name-mangled by emit_copy_cname, matching its per-inst struct type) —
     * mirrors emit_native_struct_def. A non-generic / single-inst struct emits
     * one, its inst (struct_single_inst) NULL / the sole instantiation. */
    const struct velo_lang_type *insts[VELO_CG_MAX_INSTS];
    int count = struct_copy_emitted_insts(cg, sdecl, insts);
    for (int k = 0; k < count; k++) {
        emit_native_struct_copy_one(cg, mod, sdecl, insts[k]);
    }
}

/* @ref cx_struct_move_cname (codegen_stmt_internal.h). */
cx_node_t *
cx_struct_move_cname(cg_t *cg, const velo_ast_node_t *sdecl,
                     const struct velo_lang_type *inst)
{
    cx_node_t *seq = cx_seq(cg);
    char suffix[CG_CNAME_BUF_MAX];
    if (!struct_suffix_buf(cg, inst, suffix, sizeof suffix)) {
        cg_fail(cg, sdecl, VELO_CG_UNSUPPORTED,
                "a generic struct's handle move has no native name");
        return seq;
    }
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_user_name_pfx, sdecl->mod_id, sdecl,
                         "velo_cguser_move_", NULL, 0, NULL));
    cx_push(cg, seq, cx_textf(cg, "%s", suffix));
    return seq;
}

/* The head of velo_cguser_move_<S>: a definition's, or a prototype's. */
static void
emit_struct_move_head(cg_t *cg, cx_node_t *seq, uint16_t mod,
                      const velo_ast_node_t *sdecl,
                      const struct velo_lang_type *inst)
{
    cx_push(cg, seq, cx_text(cg, "static struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, inst, 0,
                         NULL));
    cx_push(cg, seq, cx_text(cg, " *\n"));
    cx_push(cg, seq, cx_struct_move_cname(cg, sdecl, inst));
    cx_push(cg, seq, cx_text(cg, "(velo_arena_t *velo__arena, const struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, inst, 0,
                         NULL));
    cx_push(cg, seq,
            cx_text(cg, " *velo__src, velo_cgdict_ii *velo__seen, "
                        "velo_lang_handle_holder_t *velo__h, "
                        "velo_lang_socket_pool_t *velo__sockets, "
                        "velo_lang_file_pool_t *velo__files)"));
}

void
emit_native_struct_move_proto(cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *sdecl)
{
    const struct velo_lang_type *insts[VELO_CG_MAX_INSTS];
    int count = struct_copy_insts(cg, sdecl, insts);
    for (int k = 0; k < count; k++) {
        if (!struct_inst_moves_handles(cg, sdecl, insts[k])) {
            continue;
        }
        cx_node_t *seq = cx_seq(cg);
        emit_struct_move_head(cg, seq, mod, sdecl, insts[k]);
        cx_push(cg, seq, cx_text(cg, ";\n"));
        cx_write(cg, seq);
    }
}

/* velo_cguser_move_<S> for one instantiation @p inst (NULL: a non-generic):
 * emit_native_struct_copy_graph's worker, with each handle field handed to the
 * holder as the copy passes it. Always threaded: the map is what keeps a
 * shared node shared and ends a cycle. */
static void
emit_native_struct_move_one(cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *sdecl,
                            const struct velo_lang_type *inst)
{
    struct tsubst_entry sub[2];
    int nsub = struct_inst_subst(sdecl, inst, sub);
    tsubst_saved_t save = tsubst_bind(sub, nsub);
    cx_node_t *seq = cx_seq(cg);
    emit_struct_move_head(cg, seq, mod, sdecl, inst);
    cx_push(cg, seq, cx_text(cg, "\n{\n"));
    cx_push(cg, seq,
            cx_text(cg, "    if (velo__src == NULL) {\n        return NULL;\n"
                        "    }\n"));
    cx_push(cg, seq, cx_text(cg, "    struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, inst, 0,
                         NULL));
    cx_push(cg, seq,
            cx_text(cg, " *velo__hit = velo_cgseen_get(velo__seen, "
                        "velo__src);\n"
                        "    if (velo__hit != NULL) {\n"
                        "        return velo__hit;\n    }\n"));
    cx_push(cg, seq, cx_text(cg, "    struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_struct_cname, mod, sdecl, NULL, inst, 0,
                         NULL));
    cx_push(cg, seq, cx_struct_alloc(cg, sdecl, "velo__arena"));
    cx_push(cg, seq,
            cx_text(cg, "    (void)velo_cgseen_put(velo__arena, velo__seen, "
                        "velo__src, velo__o);\n"));
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        const struct velo_lang_type *ft = field_type(sdecl, inst, f);
        cg_ctype_t ct = field_ctype(cg, sdecl, inst, f);
        cg_copy_value_define(cg, ft);
        cx_push(cg, seq, cx_text(cg, "    velo__o->"));
        cx_push(cg, seq, cx_ident(cg, f->text, f->text_len));
        cx_push(cg, seq, cx_text(cg, " = "));
        if (ct == CT_SOCKET || ct == CT_FILE) {
            cx_push(cg, seq, cx_text(cg, "velo__src->"));
            cx_push(cg, seq, cx_ident(cg, f->text, f->text_len));
            cx_push(cg, seq,
                    cx_text(cg, ct == CT_SOCKET
                                    ? ";\n    velo_lang_handle_hold_socket("
                                      "velo__h, velo__sockets, velo__src->"
                                    : ";\n    velo_lang_handle_hold_file("
                                      "velo__h, velo__files, velo__src->"));
            cx_push(cg, seq, cx_ident(cg, f->text, f->text_len));
            cx_push(cg, seq, cx_text(cg, ")"));
        } else if (ct == CT_STRUCT && struct_type_moves_handles(cg, ft)) {
            const struct velo_lang_type *rt = tsubst_resolve(ft);
            const velo_ast_node_t *fs = nominal_decl(rt);
            cx_push(cg, seq,
                    cx_struct_move_cname(
                        cg, fs,
                        struct_decl_is_generic(fs) ? tsubst_deep(rt) : NULL));
            cx_push(cg, seq, cx_text(cg, "(velo__arena, velo__src->"));
            cx_push(cg, seq, cx_ident(cg, f->text, f->text_len));
            cx_push(cg, seq,
                    cx_text(cg, ", velo__seen, velo__h, velo__sockets, "
                                "velo__files)"));
        } else {
            cg_copy_value_push(cg, seq, ft, ct, "velo__src->", f->text,
                               f->text_len, true);
        }
        cx_push(cg, seq, cx_text(cg, ";\n"));
    }
    cx_push(cg, seq, cx_text(cg, "    return velo__o;\n}\n\n"));
    cx_write(cg, seq);
    tsubst_restore(save);
}

void
emit_native_struct_move(cg_t *cg, uint16_t mod, const velo_ast_node_t *sdecl)
{
    const struct velo_lang_type *insts[VELO_CG_MAX_INSTS];
    int count = struct_copy_insts(cg, sdecl, insts);
    for (int k = 0; k < count; k++) {
        if (struct_inst_moves_handles(cg, sdecl, insts[k])) {
            emit_native_struct_move_one(cg, mod, sdecl, insts[k]);
        }
    }
}

/* The generated-name prefix for a container-of-struct deep-copy helper: a List,
 * str-keyed Dict, or int-keyed Dict whose element / value is the struct. */
const char *
container_copy_pfx(cg_ctype_t ft)
{
    switch (ft) {
    case CT_LIST_I64:
        return "velo_cguser_copylist_";
    case CT_SET_STRUCT:
        return "velo_cguser_copyset_";
    case CT_DICT_SI:
        return "velo_cguser_copydict_si_";
    case CT_DICT_II:
        return "velo_cguser_copydict_ii_";
    default:
        return NULL;
    }
}

/* Emit the forward declaration of a container-of-struct copy helper
 * `<pfx><S>__rec(velo_arena_t *, const <C> *, velo_cgdict_ii *)` — emitted for
 * every used (element-struct, container-kind) before any body, since a struct
 * __rec and a container copy can be mutually recursive (a List[Tree] copy calls
 * Tree__rec, which copies its children: List[Tree]). */
void
emit_native_container_copy_proto(cg_t *cg, uint16_t mod,
                                 const velo_ast_node_t *es, cg_ctype_t ft)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "static "));
    cx_push(cg, seq, cx_text(cg, container_c_type(ft)));
    cx_push(cg, seq, cx_text(cg, " *"));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_user_name_pfx, mod, es,
                         container_copy_pfx(ft), NULL, 0, NULL));
    cx_push(
        cg, seq,
        cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "rec(velo_arena_t *, const "));
    cx_push(cg, seq, cx_text(cg, container_c_type(ft)));
    cx_push(cg, seq, cx_text(cg, " *, velo_cgdict_ii *);\n"));
    cx_write(cg, seq);
}

/* The cycle/sharing-safe copy for a List / Set / Dict whose element / value
 * is a struct: `<pfx><S>__rec(arena, src, seen)` copies the container,
 * deep-copying each element / value through the element struct's __rec
 * worker threading the SHARED src->copy map — so a struct shared across
 * elements, or a cycle through the container, copies exactly once. Str keys
 * are deep-copied, int keys copied. NULL-safe. Called by a struct field's
 * copy (with the field's seen), by the bare boundary (which seeds a fresh
 * seen), and by a minted copy holding such a container. A List /
 * Dict body is the copy generator's (emit_copy_container_of_struct); a struct
 * SET rebuilds through the hashed grower here. */
void
emit_native_container_copy_one(cg_t *cg, uint16_t mod,
                               const velo_ast_node_t *es, cg_ctype_t ft)
{
    if (ft != CT_SET_STRUCT) {
        /* a List / Dict of structs takes the minted copy
         * generator's loop shape (codegen_copy.c) -- the flat dup recorded,
         * each slot through the element struct's __rec, one map. Only a
         * struct SET keeps the hashed rebuild below. */
        emit_copy_container_of_struct(cg, es, ft);
        return;
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "static velo_list_i64 *\n"));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_user_name_pfx, mod, es,
                         container_copy_pfx(ft), NULL, 0, NULL));
    cx_push(cg, seq,
            cx_text(cg, VELO_MANGLE_JOINT_INTERNAL
                    "rec(velo_arena_t *velo__arena, const "
                    "velo_list_i64 *velo__src, velo_cgdict_ii "
                    "*velo__seen)\n{\n"
                    "    if (velo__src == NULL) {\n        return NULL;\n"
                    "    }\n"));
    /* The container is itself a graph node: a hit in the shared
     * seen-map is the copy a first path already made (one container however
     * many fields reach it, as the VM's cow_map), and the new container is
     * recorded BEFORE the element loop so a cycle back to it finds the
     * (half-built) copy instead of recursing. */
    cx_push(cg, seq,
            cx_text(cg, "    velo_list_i64 *velo__hit = (velo_list_i64 *)"
                        "velo_cgseen_get(velo__seen, velo__src);\n"
                        "    if (velo__hit != NULL) {\n"
                        "        return velo__hit;\n    }\n"
                        "    velo_list_i64 *velo__r = velo_cglist_i64_new("
                        "velo__arena, (const int64_t *)0, 0);\n"
                        "    (void)velo_cgseen_put(velo__arena, velo__seen, "
                        "velo__src, velo__r);\n"
                        "    for (int64_t velo__k = 0; velo__k < "
                        "velo__src->velo__len; velo__k++) {\n"));
    /* A struct set carries each element's CACHED hash into the
     * copy through the shared grower, which keeps the index current,
     * so a crossing (spawn arg, await, send/recv) runs no user dunder;
     * the source's members are distinct, so nothing is probed. */
    cx_push(cg, seq,
            cx_text(cg, "        velo_cglist_i64_append_hashed("
                        "velo__arena, velo__r, (int64_t)(uintptr_t)"));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_copy_cname, es->mod_id, es, NULL, NULL, 0,
                         NULL));
    cx_push(
        cg, seq,
        cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "rec(velo__arena, (struct "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_user_name_pfx, es->mod_id, es,
                         cg->user_prefix, NULL, 0, NULL));
    cx_push(cg, seq,
            cx_text(cg, " *)(uintptr_t)velo__src->velo__items[velo__k], "
                        "velo__seen), velo__src->velo__hashes[velo__k]);\n"));
    cx_push(cg, seq, cx_text(cg, "    }\n    return velo__r;\n}\n\n"));
    cx_write(cg, seq);
}

/* program_any_lambda_capture's predicate for struct_needs_container_copy: a
 * capture that is a container of kind @p ctx->ft whose element / value struct
 * is @p ctx->es. */
struct capture_container_key {
    const velo_ast_node_t *es;
    cg_ctype_t ft;
};

/* Does container ctype @p ct answer a query for kind @p ft: that kind, or,
 * when @p ft is CT_OTHER, any kind with a copy helper (container_copy_pfx)? */
static bool
container_kind_matches(cg_ctype_t ct, cg_ctype_t ft)
{
    return ft == CT_OTHER ? container_copy_pfx(ct) != NULL : ct == ft;
}

static bool
capture_is_container_of(const cg_t *cg, const struct velo_lang_type *t,
                        const void *ctx)
{
    const struct capture_container_key *k = ctx;
    (void)cg;
    return t != NULL && container_kind_matches(ctype_of_type(t), k->ft) &&
           container_elem_struct_of(t) == k->es;
}

/* One (container ctype, element struct) pair a `.deepcopy()` receiver has. */
struct cg_container_hit {
    cg_ctype_t ct;
    const velo_ast_node_t *es;
    struct cg_container_hit *next;
};

struct deepcopy_collect {
    cg_t *cg;
    bool oom;
};

/* program_deepcopies' predicate for the collecting walk: records the pair and
 * answers false so the walk visits every receiver (true only on OOM). */
static bool
deepcopy_collect_pred(const cg_t *cg, const struct velo_lang_type *t,
                      const void *ctx)
{
    (void)cg;
    struct deepcopy_collect *c = (struct deepcopy_collect *)ctx;
    const velo_ast_node_t *es = container_elem_struct_of(t);
    if (es == NULL) {
        return false;
    }
    cg_ctype_t ct = ctype_of_type(t);
    for (const struct cg_container_hit *o = c->cg->memo_deepcopy_hits;
         o != NULL; o = o->next) {
        if (o->es == es && o->ct == ct) {
            return false;
        }
    }
    struct cg_container_hit *h = velo_arena_alloc(&c->cg->cx_arena, sizeof *h);
    if (h == NULL) {
        c->oom = true;
        return true;
    }
    h->ct = ct;
    h->es = es;
    h->next = c->cg->memo_deepcopy_hits;
    c->cg->memo_deepcopy_hits = h;
    return false;
}

/* The unmemoized walk program_deepcopies_container_of must equal. */
bool
program_deepcopies_container_of_walk(const cg_t *cg, const velo_ast_node_t *es,
                                     cg_ctype_t ft)
{
    struct capture_container_key key = {es, ft};
    return program_deepcopies(cg, capture_is_container_of, &key);
}

/* Is there an `x.deepcopy()` of a container of kind @p ft (any kind with a
 * copy helper when CT_OTHER) whose element / value struct is @p es? ONE walk
 * collects the distinct pairs; each ask is then a scan of that short list
 * (struct_needs_container_copy asks per struct, and a walk per ask is O(structs
 * x program)). The memo holds the UNBOUND answer: asked under a generic
 * substitution (struct_is_graph_node_inst), the walk answers instead. @p es is
 * non-NULL. */
bool
program_deepcopies_container_of(const cg_t *cg, const velo_ast_node_t *es,
                                cg_ctype_t ft)
{
    cg_t *m = (cg_t *)cg; /* the memo is logically const */
    assert(es != NULL);
    if (tsubst_bound()) {
        return program_deepcopies_container_of_walk(cg, es, ft);
    }
    if (!m->memo_deepcopy_done) {
        struct deepcopy_collect c = {m, false};
        tsubst_assert_unbound();
        (void)program_deepcopies(cg, deepcopy_collect_pred, &c);
        if (c.oom) {
            m->memo_deepcopy_hits = NULL;
            return program_deepcopies_container_of_walk(cg, es, ft);
        }
        m->memo_deepcopy_done = true;
    }
    for (const struct cg_container_hit *h = m->memo_deepcopy_hits; h != NULL;
         h = h->next) {
        if (h->es == es && container_kind_matches(h->ct, ft)) {
            return true;
        }
    }
    return false;
}

/* True if struct @p es is used as the element of a List / value of a Dict of
 * kind @p ft (CT_LIST_I64 / CT_DICT_SI / CT_DICT_II) anywhere — a struct FIELD
 * or a task/method PARAM/RETURN (the bare boundary) — so its container copy
 * helper `container_copy_pfx(ft)<es>__rec` is emitted and referenced. */
bool
struct_needs_container_copy(const cg_t *cg, const velo_ast_node_t *es,
                            cg_ctype_t ft)
{
    /* A CHANNEL of that container is the same bare boundary: the send
     * deep-copies the element through this very helper. Checked over task AND
     * method bodies, since a channel may appear in no signature at all (minted
     * and used inside one function). */
    if (program_has_chan_of_container_of_struct(cg, es, ft)) {
        return true;
    }
    /* A lambda CAPTURING such a container: its crossing copy
     * rebuilds the container through this helper, threading its seen-map;
     * the element struct is a graph node for the same capture
     * (program_lambda_captures_struct), so the helper's proto is emitted. */
    struct capture_container_key key = {es, ft};
    if (program_any_lambda_capture(cg, capture_is_container_of, &key)) {
        return true;
    }
    /* An `x.deepcopy()` of such a container: the E1 mechanism
     * it reuses (push_byref_copy_call's CONTAINER_REC arm) calls this very
     * helper. */
    if (program_deepcopies_container_of(cg, es, ft)) {
        return true;
    }
    /* A minted copy holding such a container at any depth (`List[List[S]]`
     * copied by `.deepcopy()` or across a crossing) names this helper for its
     * inner level. */
    if (program_copy_minted_reaches_struct(cg, es, ft)) {
        return true;
    }
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL && !decl_is_extern(d)) {
            /* A GENERIC struct's container-of-struct field is only such under
             * an instantiation (`xs: List[T]` is list<es> only at Bag[es]) —
             * bind each of d's instantiations so field_ctype / field_ref_struct
             * resolve the element (mirrors struct_is_ref_target). Without this
             * a generic's List[Point] field goes unseen and Point's list-copy
             * helper is never emitted, though the field-copy references it. */
            if (struct_decl_is_generic(d)) {
                const struct velo_lang_type *insts[VELO_CG_MAX_INSTS];
                int count = struct_copy_insts(cg, d, insts);
                for (int k = 0; k < count; k++) {
                    struct tsubst_entry sub[2];
                    int nsub = struct_inst_subst(d, insts[k], sub);
                    tsubst_saved_t save = tsubst_bind(sub, nsub);
                    bool hit = false;
                    for (size_t j = 0; j < d->items.count && !hit; j++) {
                        const velo_ast_node_t *f = d->items.items[j];
                        hit = (field_ctype(cg, d, insts[k], f) == ft &&
                               field_ref_struct(cg, d, f) == es) ||
                              cg_copy_minted_field_reaches_struct(
                                  cg, field_type(d, insts[k], f), es, ft);
                    }
                    tsubst_restore(save);
                    if (hit) {
                        return true;
                    }
                }
                continue;
            }
            for (size_t j = 0; j < d->items.count; j++) {
                const velo_ast_node_t *f = d->items.items[j];
                if ((field_ctype(cg, d, NULL, f) == ft &&
                     field_ref_struct(cg, d, f) == es) ||
                    cg_copy_minted_field_reaches_struct(
                        cg, field_type(d, NULL, f), es, ft)) {
                    return true;
                }
            }
        }
    }
    /* A task or METHOD parameter/return (methods too). */
    return program_sig_has_container_of_struct(cg, es, ft);
}

/* Does struct @p s provide protocol slot @p m — same method name, and the same
 * CTYPES (return + params)?
 *
 * The name alone is not enough, and that is not a namespacing nicety: the
 * dispatch helper below emits `return <struct>_<m>(…)` into a function typed
 * from the PROTOCOL's slot, so a struct whose same-named method has a different
 * type makes the generated C fail to compile. Two protocols that share a method
 * name and disagree on its type is all it takes — `IntShape.area -> int` beside
 * `StrShape.area -> str` puts the str-returning struct in the int-returning
 * switch. It reproduces on a single-module program, and a second way in is
 * two modules each declaring a `protocol Shape`.
 *
 * CTYPE, not type, and the gap is real though this check does not close it:
 * cg_ctype_t erases WHICH struct, so `take(self, p: Point)` and
 * `take(self, c: Circle)` are both CT_STRUCT and still collide. That is the
 * residue documented beside mono_clone and struct_lookup_any —
 * same shape, same reason. It always fails LOUDLY at the C compiler
 * rather than dispatching to the wrong method, which is why a coarse check is
 * an honest improvement rather than half a fix.
 *
 * A struct that matches but was never meant to implement the protocol only
 * contributes an unreachable `case` — tags are globally unique, so it is dead
 * and well-typed. The CHECKER owns real protocol satisfaction (invariantly, so
 * anything it accepts matches here); this is the backend declining to write C
 * it can already see is ill-typed. */
bool
struct_provides_slot(const cg_t *cg, const velo_ast_node_t *s,
                     const velo_ast_node_t *m)
{
    const velo_ast_node_t *sm = method_of(s, m->text, m->text_len);
    if (sm == NULL || sm->items.count != m->items.count) {
        return false;
    }
    if (task_ret_ctype(cg, sm) != task_ret_ctype(cg, m)) {
        return false;
    }
    /* Receiver mutability is part of the slot's signature (*
     * typecheck_types_proto.c's struct_satisfies_protocol has the argument): a
     * `mut self` method never sits in a `self` slot's switch, nor the reverse.
     */
    if (m->items.count > 0 &&
        sm->items.items[0]->flag != m->items.items[0]->flag) {
        return false;
    }
    /* Params from 1: items[0] is `self`, typed as each side's own receiver.
     * A `mut` parameter is part of the slot's signature too (the same
     * predicate's twin). */
    for (size_t i = 1; i < m->items.count; i++) {
        if (param_ctype(cg, sm->items.items[i]) !=
                param_ctype(cg, m->items.items[i]) ||
            sm->items.items[i]->flag != m->items.items[i]->flag) {
            return false;
        }
    }
    return true;
}

/* The prologue guard of a STRUCT method: `if (self == NULL) {
 * <latch> <bail> }`, or NULL when @p task takes no `self`. Struct values are
 * by-pointer, so a None receiver is a NULL self that would otherwise run the
 * body (returning a value, or faulting at the body's own field read, on the
 * wrong line and with the wrong wording). The VM faults at the CALL, and the
 * latch carries no site of its own, so the caller's statement is blamed. An
 * enum's `self` is a value, never NULL, so the callers pass struct methods
 * only. Read by BOTH method emitters: the sync one (emit_native_task_one) and
 * the async run_fn (emit_native_async_run). @p bail is the leave the caller's
 * function uses. The program is fallible whenever it makes such a call
 * (node_has_fallible, codegen_feature.c), so velo__err exists. */
cx_node_t *
cx_method_none_guard(cg_t *cg, const velo_ast_node_t *task, cx_node_t *bail)
{
    if (task->items.count == 0 || task->items.items[0]->text_len != 4 ||
        memcmp(task->items.items[0]->text, "self", 4) != 0) {
        return NULL;
    }
    cx_node_t *g = cx_seq(cg);
    cx_push(cg, g, cx_indent(cg));
    cx_push(cg, g, cx_text(cg, "if (self == NULL) {\n"));
    cg->indent++;
    cx_push(cg, g, cx_indent(cg));
    cx_push(cg, g, cx_method_on_none_latch(cg, task->text, task->text_len));
    cx_push(cg, g, cx_text(cg, "\n"));
    cx_push(cg, g, cx_indent(cg));
    cx_push(cg, g, bail);
    cg->indent--;
    cx_push(cg, g, cx_indent(cg));
    cx_push(cg, g, cx_text(cg, "}\n"));
    return g;
}

/* The latch of a method call on a None receiver: the error code
 * plus the VM's wording with the method name baked in as a C literal (the
 * name is static at every emitter site). ONE copy for the three native readers
 * -- the protocol dispatch helper (below), the async protocol thunk
 * (codegen_async_spawn.c) and the plain-struct method prologue
 * (codegen_task.c) -- over faultmsg.h's value-baking row. */
cx_node_t *
cx_method_on_none_latch(cg_t *cg, const char *name, size_t len)
{
    return cx_textf(cg,
                    "*velo__err = VELO_ERROR_LANG_RUNTIME; "
                    "velo_cgmsg(\"" VELO_LANG_FAULT_METHOD_ON_NONE_FMT "\");",
                    (int)len, name);
}

/* One dispatch function per (protocol, method): switch on a protocol value's
 * runtime tag (the receiver struct's declaration index) and forward to that
 * struct's concrete method. Emitted after the method forward declarations. */
void
emit_native_dispatch_helpers(cg_t *cg)
{
    for (size_t pi = 0; pi < cg->prog->items.count; pi++) {
        const velo_ast_node_t *p = cg->prog->items.items[pi];
        if (p->kind != VELO_AST_PROTOCOL_DECL || p->b == NULL) {
            continue;
        }
        emit_decl_doc_label(cg, p, "protocol",
                            "the dispatch helpers below are its C surface");
        for (size_t mi = 0; mi < p->b->items.count; mi++) {
            const velo_ast_node_t *m = p->b->items.items[mi];
            /* SKIP a slot whose thunk cannot be written — some satisfying
             * struct implements it by PARKING, so it has no plain symbol for
             * an arm to call. The SAME predicate the gate reads,
             * so the two cannot drift: every plain call site to such a slot
             * declines (native_expr_ok's protocol arm), and a dispatch in an
             * admitted ROOT position takes the async switch instead
             * (lower_native_proto_dispatch_spawn), which spawns each
             * implementation's `_run` machine and needs no thunk at all. An
             * emitted-but-unused thunk would be harmless
             * (-Wno-error=unused-function); an emitted-but-UNCOMPILABLE one is
             * the defect this closes. */
            if (!protocol_decl_dispatch_ok(cg, p, m->text, m->text_len)) {
                continue;
            }
            cg_ctype_t rt = task_ret_ctype(cg, m);
            cx_node_t *seq = cx_seq(cg);
            cx_push(cg, seq, cx_text(cg, "static "));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_native_type, p->mod_id,
                                 task_ret_struct(cg, m), NULL, task_ret_type(m),
                                 (int)rt, NULL));
            cx_push(cg, seq, cx_text(cg, "\n"));
            cx_push(cg, seq,
                    cx_member_cname(cg, "velo_dispatch_", p->mod_id, p, m->text,
                                    m->text_len));
            cx_push(cg, seq, cx_text(cg, "("));
            if (native_uses_arena(cg)) {
                cx_push(cg, seq, cx_text(cg, "velo_arena_t *velo__arena, "));
            }
            if (cg->native_has_files) {
                cx_push(cg, seq,
                        cx_text(cg, "velo_lang_file_pool_t *velo__files, "));
            }
            if (cg->native_has_channels) {
                cx_push(cg, seq,
                        cx_text(cg, "velo_chan_pool_t *velo__chans, "));
            }
            if (cg->native_has_sockets) {
                cx_push(
                    cg, seq,
                    cx_text(cg, "velo_lang_socket_pool_t *velo__sockets, "));
            }
            if (cg->native_has_fallible) {
                cx_push(cg, seq, cx_text(cg, "velo_error_code_t *velo__err, "));
            }
            cx_push(cg, seq, cx_text(cg, "velo_cgproto velo__self"));
            /* Real params follow self (items[0]); a protocol method sig keeps
             * self as its first param. */
            for (size_t i = 1; i < m->items.count; i++) {
                const velo_ast_node_t *pp = m->items.items[i];
                cx_push(cg, seq, cx_text(cg, ", "));
                cx_push(cg, seq,
                        cx_delegate2(cg, cx_emit_native_type, p->mod_id,
                                     param_struct(cg, pp), NULL, param_type(pp),
                                     (int)param_ctype(cg, pp), NULL));
                cx_push(cg, seq, cx_ident(cg, pp->text, pp->text_len));
            }
            cx_push(cg, seq, cx_text(cg, ")\n{\n"));
            /* Fault on a None receiver BEFORE the tag switch. The None literal
             * form (VELO_CGPROTO_NONE_TAG) would fall to `default:` below, but
             * a None STRUCT widened into a protocol keeps its implementor's
             * real tag with a NULL obj — that hits a real `case`, which would
             * call the method with a NULL self. Testing obj is what covers both
             * forms, and it is the same NULL check the VM makes when it refuses
             * to call a method on a None value. */
            cx_push(cg, seq,
                    cx_text(cg, "    if (velo__self.velo__obj == NULL) {\n"));
            if (cg->native_has_fallible) {
                /* The VM's wording names the method — known statically here,
                 * so it is baked into the emitted literal
                 * rather than approximated. */
                cx_push(cg, seq, cx_text(cg, "        "));
                cx_push(cg, seq,
                        cx_method_on_none_latch(cg, m->text, m->text_len));
                cx_push(cg, seq, cx_text(cg, "\n"));
            }
            if (rt == CT_VOID) {
                cx_push(cg, seq, cx_text(cg, "        return;\n    }\n"));
            } else {
                /* The FAULT-EDGE value (emit_native_zero), not a bare zero: a
                 * container result is consumed by the caller's still-running
                 * statement (`len(x.items())`), so it must be the empty
                 * singleton rather than NULL. */
                cx_push(cg, seq, cx_text(cg, "        return "));
                cx_push(cg, seq,
                        cx_delegate2(cg, cx_emit_native_zero, p->mod_id,
                                     task_ret_struct(cg, m), NULL,
                                     task_ret_type(m), (int)rt, NULL));
                cx_push(cg, seq, cx_text(cg, ";\n    }\n"));
            }
            cx_push(cg, seq,
                    cx_text(cg, "    switch (velo__self.velo__tag) {\n"));
            for (size_t si = 0; si < cg->prog->items.count; si++) {
                const velo_ast_node_t *sd = cg->prog->items.items[si];
                if (sd->kind != VELO_AST_STRUCT_DECL ||
                    !struct_provides_slot(cg, sd, m)) {
                    continue;
                }
                /* A void method's arm cannot `return <call>;` — ISO C forbids
                 * returning an expression, even a void one, from a void
                 * function: call, then bare return. Reached for a PROTOCOL
                 * receiver's void slot (call_returns_void's
                 * protocol arm; a concrete void method call never
                 * dispatches). */
                if (rt == CT_VOID) {
                    cx_push(cg, seq,
                            cx_textf(cg, "    case %d:\n        ",
                                     struct_index(cg, sd)));
                } else {
                    cx_push(cg, seq,
                            cx_textf(cg, "    case %d:\n        return ",
                                     struct_index(cg, sd)));
                }
                cx_push(cg, seq,
                        cx_member_cname(cg, cg->user_prefix, p->mod_id, sd,
                                        m->text, m->text_len));
                cx_push(cg, seq, cx_text(cg, "("));
                if (native_uses_arena(cg)) {
                    cx_push(cg, seq, cx_text(cg, "velo__arena, "));
                }
                if (cg->native_has_files) {
                    cx_push(cg, seq, cx_text(cg, "velo__files, "));
                }
                if (cg->native_has_channels) {
                    cx_push(cg, seq, cx_text(cg, "velo__chans, "));
                }
                if (cg->native_has_sockets) {
                    cx_push(cg, seq, cx_text(cg, "velo__sockets, "));
                }
                if (cg->native_has_fallible) {
                    cx_push(cg, seq, cx_text(cg, "velo__err, "));
                }
                cx_push(cg, seq, cx_text(cg, "(struct "));
                cx_push(cg, seq,
                        cx_delegate2(cg, cx_emit_struct_cname, p->mod_id, sd,
                                     NULL, NULL, 0, NULL));
                cx_push(cg, seq, cx_text(cg, " *)velo__self.velo__obj"));
                for (size_t i = 1; i < m->items.count; i++) {
                    const velo_ast_node_t *pp = m->items.items[i];
                    cx_push(cg, seq, cx_text(cg, ", "));
                    cx_push(cg, seq, cx_ident(cg, pp->text, pp->text_len));
                }
                if (rt == CT_VOID) {
                    cx_push(cg, seq, cx_text(cg, ");\n        return;\n"));
                } else {
                    cx_push(cg, seq, cx_text(cg, ");\n"));
                }
            }
            /* Unreachable — the checker guarantees a satisfying concrete type.
             */
            cx_push(cg, seq, cx_text(cg, "    default:\n"));
            if (cg->native_has_fallible) {
                cx_push(cg, seq,
                        cx_text(cg, "        velo_cgfault(velo__err);\n"));
            }
            /* A void method dispatches through a void C function: bare
             * return (`return 0;` there violates ISO C). */
            if (rt == CT_VOID) {
                cx_push(cg, seq, cx_text(cg, "        return;\n    }\n}\n\n"));
            } else {
                /* The fault-edge value, as at the None-receiver arm above. */
                cx_push(cg, seq, cx_text(cg, "        return "));
                cx_push(cg, seq,
                        cx_delegate2(cg, cx_emit_native_zero, p->mod_id,
                                     task_ret_struct(cg, m), NULL,
                                     task_ret_type(m), (int)rt, NULL));
                cx_push(cg, seq, cx_text(cg, ";\n    }\n}\n\n"));
            }
            cx_write(cg, seq);
        }
    }
}

/* Emit the fault-site table and its accessor (T2b), LAST — the rows are
 * interned as the bodies lower, so the array is only complete once they have.
 *
 * The accessor exists so the table has a reader inside the emitted unit: a
 * `static const` array read only by the appended driver is an unused variable
 * for anyone who compiles `--emit-c` output with a main of their own, and every
 * warning class is fatal under tools/codegen_parity.cflags. It also keeps the
 * driver off the array's name and shape.
 *
 * Emitted exactly when `velo__status` is (native_has_fallible), which is the
 * same latch VELO_CG_MAIN_FALLIBLE publishes — so a driver that guards on that
 * macro can call this unconditionally.
 *
 * THE ACCESSOR'S LINKAGE IS PER MODE, and that is what lets two generated
 * fallible units share a binary (the EMB4 finding). The name is fixed
 * — the emitter picks it and no author can move it — so an EXTERNAL definition
 * in every fallible unit is a duplicate symbol the moment a host links two of
 * them, which is a real ceiling on "a shell whose commands are velo modules"
 * (measured: `ld` reports `multiple definition of velo_cg_fault_site`, and it
 * is the ONLY collision — every other emitted symbol in module mode is already
 * `static` or per-module-name). The fix is the linkage the reader census asks
 * for, one arm per emit mode:
 *
 *   - `--emit-c`   EXTERNAL. The appended host driver
 *                  (tests/system/codegen_driver.c) declares it itself and reads
 *                  a fault's position through it; it is a different TU, so
 *                  nothing weaker works. A program links ONE such unit by
 *                  construction — it has one `main`.
 *   - `--emit-lib` STATIC. The one reader is the `@export` wrapper this same
 *                  unit emits (emit_export_wrapper), which fills the
 *                  `velo_export_err_t` out-parameter from it. `--emit-lib`
 *                  refuses a unit with no `@export`, and every wrapper emits
 *                  that read whenever native_has_fallible — so the static
 *                  accessor always has a caller and can never be an
 *                  unused-function error. (An explicit await's child-line
 *                  print, emit_child_fault_print, is a second reader in
 *                  principle; an `@export` cannot be async, so no lib unit
 *                  reaches one today. codegen_program.c forward-declares the
 *                  accessor ahead of the bodies with this same linkage.)
 *   - `--emit-module` STATIC. The reader is the entry's epilogue, which puts
 *                  the position in the task's result slot
 *                  (emit_module_result_finish), and native_has_fallible is what
 *                  makes it read one, so the accessor always has a caller. A
 *                  row names the source by its BASENAME: a checked-in unit must
 *                  not depend on where its source was when it was emitted. */
void
emit_fault_site_table(cg_t *cg)
{
    if (!cg->native_has_fallible || cg->failed) {
        return;
    }
    const char *linkage = cg->lib_mode || cg->module_mode ? "static " : "";
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, "/* Fault sites: where each runtime fault edge is in "
                        "source (T2b).\n"
                        " * Row 0 is \"no position recorded\". */\n"
                        "static const velo_cg_site_t velo__sites[] = {\n"));
    /* Row 0 always exists, even for a program whose statements interned none.
     */
    int rows = cg->nfault_sites > 0 ? cg->nfault_sites : 1;
    for (int i = 0; i < rows; i++) {
        const char *path =
            i < cg->nfault_sites ? cg->fault_sites[i].path : NULL;
        uint32_t line = i < cg->nfault_sites ? cg->fault_sites[i].line : 0;
        uint32_t col = i < cg->nfault_sites ? cg->fault_sites[i].col : 0;
        cx_push(cg, seq, cx_text(cg, "    {"));
        if (path != NULL) {
            if (cg->module_mode) {
                for (const char *c = path; *c != '\0'; c++) {
                    if (*c == '/' || *c == '\\') {
                        path = c + 1;
                    }
                }
            }
            cx_push(cg, seq,
                    cx_copy_n(cg, CX_CSTR, path, (uint32_t)strlen(path)));
        } else {
            cx_push(cg, seq, cx_text(cg, "NULL"));
        }
        cx_push(cg, seq, cx_textf(cg, ", %u, %u},\n", line, col));
    }
    cx_push(cg, seq,
            cx_textf(cg,
                     "};\n\n"
                     "%sconst velo_cg_site_t *velo_cg_fault_site(int32_t "
                     "velo__i);\n"
                     "%sconst velo_cg_site_t *\n"
                     "velo_cg_fault_site(int32_t velo__i)\n"
                     "{\n"
                     "    if (velo__i < 0 ||\n"
                     "        (size_t)velo__i >=\n"
                     "            sizeof velo__sites / sizeof "
                     "velo__sites[0]) {\n"
                     "        return &velo__sites[0];\n"
                     "    }\n"
                     "    return &velo__sites[velo__i];\n"
                     "}\n\n",
                     linkage, linkage));
    cx_write(cg, seq);
}
