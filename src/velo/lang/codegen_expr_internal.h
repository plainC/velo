/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_expr_internal.h
 * @brief C backend seam: expression lowering, rendering and sequencing.
 *
 * lower_native_expr (codegen_expr*.c); slots, value rendering and print
 * (codegen_render.c, codegen_render_desc.c); evaluation-order sequencing and
 * argument temps (codegen_seq.c). Map of every seam: codegen_internal.h.
 */

#ifndef VELO_LANG_CODEGEN_EXPR_INTERNAL_H
#define VELO_LANG_CODEGEN_EXPR_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_internal.h"

/* The two halves a struct slot-cast concatenates, and the width they need.
 *
 * DERIVED, and named, because a caller guessing a number here does not find
 * out at the guess — it finds out at the C compiler, or not at all. A struct
 * cast is `(struct ` + a user C name + its instantiation suffix + ` *)`, and
 * both halves grew when the mangling joints did: a family joint costs ten
 * bytes per TYPE ARGUMENT over the bare separator, twenty for a
 * two-parameter generic. Two callers had hard-coded 128, which was
 * comfortable at three bytes and eight short at thirteen: the cast lost its
 * ` *)`, ran into the expression after it, and `--emit-c` reported success
 * while gcc reported `expected ')'`. The same shape as CG_FOR_TEMP_NAME_MAX,
 * and the same fix — derive it, so the fit is an identity rather than a
 * margin someone once measured. Declared here (rather than codegen.c, their
 * original home) because codegen_stmt.c's slot-expression buffers are
 * sized with CG_SLOT_EXPR_MAX too. */
#define CG_SLOT_USER_NAME_MAX 160
#define CG_SLOT_STRUCT_SUFFIX_MAX 128
#define CG_SLOT_CAST_MAX                                                       \
    (sizeof("(struct ") - 1 + CG_SLOT_USER_NAME_MAX +                          \
     CG_SLOT_STRUCT_SUFFIX_MAX + sizeof(" *)"))

/* A slot EXPRESSION: the cast above, fronting the container access it belongs
 * to (`velo__rL0->velo__items[velo__ri0]`). Derived from the cast for the same
 * reason the cast is derived from its halves — widening the cast alone just
 * moves the truncation one frame down, which is exactly what happened: the
 * compiler's own -Wformat-truncation caught the cast being written into a
 * 256-byte expression buffer. 64 covers the access at any nesting depth the
 * emitter can reach. */
#define CG_SLOT_EXPR_MAX (CG_SLOT_CAST_MAX + 64)

/* One position in a cg_seq_group call: the ORIGINAL velo AST node (read only
 * for cg_arg_is_const_literal / node_has_call and to NAME the temp), and its
 * ALREADY-LOWERED C value — built by the CALLER with whatever per-position
 * coercion that site needs (a plain lower_native_expr, a slot-packed
 * lower_slot_store, a coerced lower_native_expr_to: cg_seq_group does not
 * care which). `ct`/`sdecl`/`ltype` are exactly cg_arg_temp_new's own three
 * type parameters, supplied by the CALLER rather than derived from `node`
 * here, because they describe the ALREADY-LOWERED VALUE's type, which is not
 * always ctype_of(node): a list/set/dict element's temp is the SLOT type
 * (CT_INT with no sdecl/ltype, since lower_slot_store already packed a float
 * or a by-pointer value into a plain int64), not the element's own static
 * type — the same distinction cg_arg_temp_new's other callers (the vararg/
 * kwargs extras) already draw. A binary operand or an index's base/subscript
 * is lowered plainly, so its item is simply {node, value, ctype_of(node),
 * expr_struct(node), node->rtype}. */
typedef struct {
    const velo_ast_node_t *node;
    cx_node_t *value;
    cg_ctype_t ct;
    const velo_ast_node_t *sdecl;
    const struct velo_lang_type *ltype;
} cg_seq_item_t;
/* The function-scope sequencing window -- codegen_seq.c's
 * cg_fn_seq_open doxygen has the contract and the site list. */
typedef struct cg_fn_seq_saved {
    cx_node_t *sink;
    int base;
    int depth;
    int indent;
    uint16_t mod;
    int active;
} cg_fn_seq_saved_t;

/* Defined in codegen_expr.c. */
cx_node_t *lower_native_expr(cg_t *cg, uint16_t mod, const velo_ast_node_t *n);
/* The value of @p n at its own type, without lower_native_expr's float
 * widening: for a destination of the expression's own type although the
 * checker marked it widened (a call through a function value's in-place arm
 * writing the call-typed temp its binding converts). */
cx_node_t *lower_native_expr_unwidened(cg_t *cg, uint16_t mod,
                                       const velo_ast_node_t *n);
cx_node_t *lower_native_expr_to(cg_t *cg, uint16_t mod,
                                const velo_ast_node_t *rhs, cg_ctype_t target);
/* lower_native_expr_to into a slot of static type @p tt (ctype @p target):
 * the one form a None landing in a `T | None` slot can take, since the
 * absent record is spelled by the SLOT's type. */
cx_node_t *lower_native_expr_to_t(cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *rhs, cg_ctype_t target,
                                  const struct velo_lang_type *tt);
/* The payload token of the `velo_cgopt_<T>` a non-optional value @p rhs
 * wraps into when it lands in a `T | None` slot: `f64` for an int the
 * checker widened, else its own type's; false (and @p buf unusable) when the
 * type has no native name. Read by lower_optional_wrap and lower_eu_ok_bind
 * (a `!` ok half bound to a `T | None` local). */
bool cg_opt_payload_token(const cg_t *cg, const velo_ast_node_t *rhs, char *buf,
                          size_t cap);

/* Defined in codegen_render.c. */
/* Prefix/suffix that wrap a container int64-slot GET so it reads back as the
 * element/value TYPE of @p n (float bit-reinterpret, str/struct pointer cast);
 * empty for a direct int/bool/enum slot. Binds a match capture from a list
 * element / dict value slot in both backends. */
cx_node_t *lower_slot_read_open(cg_t *cg, uint16_t mod,
                                const velo_ast_node_t *n);
cx_node_t *lower_slot_read_close(cg_t *cg, const velo_ast_node_t *n);
/* The NULL test of a `None` literal pattern @p pat against @p val, the typed
 * C value at its position: a sum / protocol cell tests its object, a struct
 * its pointer. Read by every emitter of a nested None position (list element,
 * mapping value, tuple position, struct field). */
cx_node_t *lower_none_value_test(cg_t *cg, const velo_ast_node_t *pat,
                                 cx_node_t *val);
/* Where a sequence pattern's value lives: the match temp `velo__match<mid>`
 * (@c fn NULL), or the value @c fn(@c ctx) builds (@c mid unused): a list
 * pointer at a list-represented (same-typed tuple or List) tuple position or
 * List element, or (pat_acc_t's @c at) a mixed tuple read from a List
 * element's slot. @c fn is called once per use and returns a fresh node each
 * time. */
typedef struct cg_seq_base {
    unsigned mid;
    cx_node_t *(*fn)(cg_t *cg, const void *ctx);
    const void *ctx;
} cg_seq_base_t;
/* The `==` / velo_cgstr_eq test for a sequence pattern's LITERAL element k
 * against the k-th slot of the list at @p b; shared by the sync + async
 * list-arm emitters (int/bool/enum/float raw ==, str by value). */
cx_node_t *lower_seq_elem_literal_cmp(cg_t *cg, uint16_t mod,
                                      const velo_ast_node_t *sub,
                                      const cg_seq_base_t *b, size_t k);
/* The one lowering of an or-pattern's condition: `(<alt> || <alt> ...)`,
 * a wildcard alternative `1`, every other alternative @p alt_fn(@p ctx)'s
 * test for that position (@p idx is the alternative's index in @p orp). Read by
 * every emitter that tests an or-pattern at a sub-position or over a tuple /
 * struct subject: lower_seq_elem_cond (list element), lower_tuple_or_cond and
 * lower_tuple_match_arm (tuple position / tuple subject), lower_pat_conds
 * (struct field), and the struct subject arms lower_any_match_arm,
 * lower_struct_match_arm and lower_goto_any_arm_test. */
typedef cx_node_t *(*cg_or_alt_cond_fn)(cg_t *cg, uint16_t mod,
                                        const velo_ast_node_t *alt, size_t idx,
                                        const void *ctx);
cx_node_t *lower_or_alts_cond(cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *orp,
                              cg_or_alt_cond_fn alt_fn, const void *ctx);
/* The capture binds of one or-pattern alternative @p alt (statements). */
typedef void (*cg_or_alt_bind_fn)(cg_t *cg, uint16_t mod, cx_node_t *seq,
                                  const velo_ast_node_t *alt, const void *ctx);
/* The binds of an or-pattern @p orp whose condition (lower_or_alts_cond with
 * @p cond_fn) held: `if (<alt 0>) { binds 0 } else if ... else { binds n-1 }`,
 * each alternative re-tested in order (the tests read the subject and compare
 * constants, so a re-test answers as the condition did) and the last bound
 * unconditionally, since some alternative matched. Nothing when the or binds
 * nothing. Read by every bind pass an or-pattern can bind in: the tuple,
 * struct-field and struct-subject binds (codegen_stmt_match.c) and
 * lower_list_seq_binds. */
void lower_or_alt_binds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                        const velo_ast_node_t *orp, cg_or_alt_cond_fn cond_fn,
                        cg_or_alt_bind_fn bind_fn, const void *ctx);
/* A FALLIBLE subject's (velo__match<mid>) error arm: an error-variant struct
 * pattern or an or of them (native_eu_pattern_ok). The condition is
 * `velo__is_err` and the variant tag in the arm's set; the binds read the
 * matched variant's captured fields from the tagged obj (an or's through
 * lower_or_alt_binds). Read by the sync (lower_eu_match_arm) and goto
 * (emit_async_eu_arm_test) eu arms. */
cx_node_t *lower_eu_err_cond(cg_t *cg, uint16_t mod, const velo_ast_node_t *pat,
                             unsigned mid);
void lower_eu_err_binds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                        const velo_ast_node_t *pat, unsigned mid);
/* The test for a sequence pattern's element k: the literal test above, or the
 * ORed tests of an or-pattern element's alternatives (lower_or_alts_cond).
 * Read by the sync and async list-arm emitters. */
cx_node_t *lower_seq_elem_cond(cg_t *cg, uint16_t mod,
                               const velo_ast_node_t *sub,
                               const cg_seq_base_t *b, size_t k);
/* A list-represented subject's (velo__match<mid>, a List or a homogeneous
 * tuple) sequence pattern -- or an or of sequence alternatives -- as one
 * condition: the length, each literal / or element's test and a nested
 * sequence element's tests. Read by the
 * sync (lower_list_match_arm) and goto (emit_async_list_arm_test) list arms. */
cx_node_t *lower_list_seq_cond(cg_t *cg, uint16_t mod,
                               const velo_ast_node_t *pat, unsigned mid);
/* The capture binds of such a pattern once lower_list_seq_cond held (an or's
 * through the alternative that matched); the same two readers. */
void lower_list_seq_binds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                          const velo_ast_node_t *pat, unsigned mid);
/* The same two over the list at base @p b: a sequence pattern at a tuple
 * position that holds a list pointer (lower_tuple_pat_conds / _binds), or at
 * a list-represented List element (seq_nested_base), lone or as an or
 * alternative there (codegen_render.c's seq_elem_alt_cond / _binds). */
cx_node_t *lower_list_seq_cond_at(cg_t *cg, uint16_t mod,
                                  const velo_ast_node_t *pat,
                                  const cg_seq_base_t *b);
void lower_list_seq_binds_at(cg_t *cg, uint16_t mod, cx_node_t *seq,
                             const velo_ast_node_t *pat,
                             const cg_seq_base_t *b);
/* A mixed-tuple sequence pattern @p pat at a list-represented subject's
 * element, the tuple value @p at's builder spells (its slot read): the
 * ` && `-led conjuncts the tuple-subject arm tests, and its binds once they
 * held. Defined in codegen_stmt_match.c; read by lower_list_seq_cond_at /
 * _binds_at and, for an or alternative at a list element, by
 * codegen_render.c's seq_elem_alt_cond / _binds. */
void lower_list_tuple_elem_conds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                                 const velo_ast_node_t *pat,
                                 const cg_seq_base_t *at);
void lower_list_tuple_elem_binds(cg_t *cg, uint16_t mod, cx_node_t *seq,
                                 const velo_ast_node_t *pat,
                                 const cg_seq_base_t *at);

/* Slot / print-statement lowering helpers — defined in codegen_render.c,
 * lower_native_expr's (codegen_expr.c) own container/render machinery;
 * codegen_stmt*.c's statement lowering shares them. */
cx_node_t *lower_slot_store(cg_t *cg, uint16_t mod, cg_ctype_t slot_ct,
                            const velo_ast_node_t *val);
/* ... a long-lived store's (MM v4 T1): a sum or protocol element's cell is
 * minted in the store's long-lived region @p ll (`velo__ll`, or a
 * destination's `velo__dst<i>`; NULL: an ordinary store), so it outlives
 * the pass. */
cx_node_t *lower_slot_store_in(cg_t *cg, uint16_t mod, cg_ctype_t slot_ct,
                               const velo_ast_node_t *val, const char *ll);
/* A store of @p val into an element / value slot of @p container (a List, a
 * Dict, a comprehension): lower_slot_store_in at its element ctype, a stored
 * union through lower_slot_store_eu at the container's element type. */
cx_node_t *lower_container_store(cg_t *cg, uint16_t mod,
                                 const velo_ast_node_t *container,
                                 const velo_ast_node_t *val, const char *ll);
/* A store of @p val into a slot whose value type is @p typed's (a `d.get`'s
 * or `d.pop`'s default: the call's own type): lower_slot_store at its ctype,
 * a stored union through lower_slot_store_eu. */
cx_node_t *lower_slot_store_as(cg_t *cg, uint16_t mod,
                               const velo_ast_node_t *typed,
                               const velo_ast_node_t *val);
/* A store of @p val into a slot holding union @p ut: an arena cell minted
 * from lower_eu_value, its pointer in the slot (the tuple cell's shape). */
cx_node_t *lower_slot_store_eu(cg_t *cg, uint16_t mod,
                               const struct velo_lang_type *ut,
                               const velo_ast_node_t *val);
void cg_slot_expr(char *buf, size_t n, cg_t *cg, cg_ctype_t ct,
                  const struct velo_lang_type *ty, const char *slot);
cx_node_t *lower_native_print_stmt(cg_t *cg, uint16_t mod,
                                   const velo_ast_node_t *n);
void cx_emit_native_zero(cg_t *cg, const cx_node_t *self);
void cx_emit_enum_cname(cg_t *cg, const cx_node_t *self);
cx_node_t *lower_chan_decode(cg_t *cg, cg_ctype_t rt, const char *bitsvar);
cx_node_t *lower_chan_encode(cg_t *cg, uint16_t mod, cg_ctype_t vt,
                             const velo_ast_node_t *v);
/* Delegate writers the async TU hands to cx_delegate2 (a user-name spelling
 * with a prefix; a native C type rendering). */
void cx_emit_user_name_pfx(cg_t *cg, const cx_node_t *self);
/* `<pfx><Owner>___S___<member>` — THE ONE MANGLER for a member of a user
 * type's scope (struct method / enum member / generator step stem /
 * dispatch helper); see the definition for the collision it closes. */
cx_node_t *cx_member_cname(cg_t *cg, const char *pfx, uint16_t mod,
                           const velo_ast_node_t *owner, const char *name,
                           uint32_t len);
/* A struct's monomorphized C type name `velo_user_<S>[___G___…]` (ast = struct
 * decl, type = instantiation) — a boundary emits a multi generic result's
 * mangled per-inst type through this. */
void cx_emit_struct_cname(cg_t *cg, const cx_node_t *self);
/* A struct's monomorphized deep-copy fn name
 * `velo_cguser_<S>___I___copy[___G___…]` (ast = struct decl, type =
 * instantiation) — a boundary CALL site names the copy fn through this so a
 * multi generic's mangled per-inst name matches its definition. */
void cx_emit_copy_cname(cg_t *cg, const cx_node_t *self);
/* A struct's monomorphized arena-constructor name `velo_new_<S>[___G___…]`
 * (ast = struct decl, type = instantiation) — an ordinary `Name(...)`
 * construction site names it through this, as does scheduler-scale Slice
 * B's complex-extern struct RESULT read (codegen_async_await.c). */
void cx_emit_ctor_cname(cg_t *cg, const cx_node_t *self);
void cx_emit_native_type(cg_t *cg, const cx_node_t *self);
/* Fold a constant tuple index (INT literal, optionally negative) into a
 * bounds-checked position of @p tt. Shared by the gate (admission) and the
 * emitter (the field read) so the two fold identically. */
bool tuple_const_pos(const struct velo_lang_type *tt,
                     const struct velo_ast_node *idx, uint32_t *out);
cg_ctype_t container_elem_ctype(const velo_ast_node_t *container);
/* Whether @p container's element / dict value slot takes a bare `None`: a
 * nullable ctype (ct_slot_takes_none) or a pointer `T | None` (NULL).
 * Readers: the list- and dict-literal gates (codegen_gate.c) and the dict
 * entry store's gate (codegen_gate_stmt.c). */
bool container_elem_takes_none(const velo_ast_node_t *container);
/* Whether `d.get(k)` call @p n wraps the found slot into a by-value
 * `T | None` (the column holds a bare T) rather than reading the slot as
 * the result. Readers: lower_call_dict_get (codegen_expr_builtin.c) and the
 * dict-read gate (codegen_gate.c). */
bool dict_get_wraps_found(const velo_ast_node_t *n);
/* The C name of an enum's string form (its `__str__` or `@derive[name]`
 * task), NULL for a plain enum; declines (cg_fail) a promised-but-missing
 * form. codegen_render.c; read there and by the derived-ops trampolines. */
cx_node_t *enum_str_callee(cg_t *cg, const velo_ast_node_t *edecl);

/* Defined in codegen_render.c. */
void cx_emit_tup_cname(cg_t *cg, const cx_node_t *self);
/* An error union's C name, as cx_emit_tup_cname spells a tuple's. */
void cx_emit_eu_cname(cg_t *cg, const cx_node_t *self);
bool render_type_ok(const cg_t *cg, cg_ctype_t ct,
                    const struct velo_lang_type *ty,
                    const velo_ast_node_t *site);
/* Is @p ty a List / Set / Dict, a pointer-payload `T | None` of one, or a
 * sum? The values `str()` renders through the print walker
 * (velo__render_str): a container by its pointer slot, a sum by an arena
 * cell of its {tag, obj} pair (lower_call_str), so no address-taking temp. */
bool str_render_shape(const struct velo_lang_type *ty);
/* The native ctypes `str(x)` renders through velo__render_str: the
 * ONE list the gate (codegen_gate.c, the BUILTIN_STR arm) and the emitter
 * (lower_call_str) both read, beside str_render_shape's type test. */
bool str_render_ct(cg_ctype_t at);
void cx_emit_task_closure(cg_t *cg, const cx_node_t *self);
void cx_emit_struct_fault_init(cg_t *cg, const cx_node_t *self);
void cx_emit_extern_lit(cg_t *cg, const cx_node_t *self);
void cx_emit_extern_free_lit(cg_t *cg, const cx_node_t *self);

/* Defined in codegen_render_desc.c. */

/* Defined in codegen_render_desc.c: intern the render
 * descriptor of a printed value of ctype @p ct / type @p ty (and every
 * descriptor and dispatcher key it reaches), returning its index in the
 * unit's descriptor table (UINT32_MAX after a latched failure);
 * cg_render_desc_none interns the literal None's. emit_render_print_decl
 * declares the print helper ahead of the bodies (native_has_print);
 * cg_render_print_call spells one call of it from a print site (@p pf the
 * `file=` temp or NULL, @p ix / @p slots the site's index and slot arrays
 * or "NULL", @p n their length, @p sep / @p end the `sep=` / `end=` temps or
 * "NULL"); emit_render_tables writes the tables, the
 * ops record and the helper's definition after the bodies. */
uint32_t cg_render_desc_intern(cg_t *cg, uint16_t mod, cg_ctype_t ct,
                               const struct velo_lang_type *ty);
uint32_t cg_render_desc_none(cg_t *cg);
/* The descriptor of struct declaration @p sd (its `#Name`, and its `__str__`
 * dispatcher key when it declares one): main's error struct. */
uint32_t cg_render_desc_struct(cg_t *cg, uint16_t mod,
                               const velo_ast_node_t *sd);
void emit_render_print_decl(cg_t *cg);
cx_node_t *cg_render_print_call(cg_t *cg, const char *pf, const char *ix,
                                const char *slots, size_t n, const char *sep,
                                const char *end);
void emit_render_tables(cg_t *cg);
/* main's error line through the walker:
 * emit_render_main_error_decl declares `velo__render_main_error` ahead of
 * the bodies (native_has_main_error); cg_render_main_error_call spells the
 * terminate-time assignment of `velo__t->velo__err_msg` from it for the
 * error struct whose descriptor is @p ix (@p has_str: it declares
 * `__str__`; @p edecl: its declaration, an ambient error struct passes its
 * first `str` field as the line's text), passing main's pool/latch FIELDS by
 * address. */
void emit_render_main_error_decl(cg_t *cg);
/* `str(container)`'s helper: declared ahead of the bodies when the program
 * renders one (native_has_str_render), defined with the tables.
 * cg_render_str_call spells the head of a call of it, up to the 8-byte slot
 * argument, for the descriptor index @p ix; the caller adds the slot and the
 * closing parenthesis. */
void emit_render_str_decl(cg_t *cg);
cx_node_t *cg_render_str_call(cg_t *cg, const char *ix);
cx_node_t *cg_render_main_error_call(cg_t *cg, uint32_t ix,
                                     const velo_ast_node_t *edecl,
                                     bool has_str);

/* The longest string literal ISO C11 guarantees, adjacent literals
 * concatenated (5.2.4.1); -Woverlength-strings. */
#define VELO_CG_STR_LIT_MAX 4095u

/* Defined in codegen_expr.c. */
/* `velo_cgstr_lit(velo__arena, ..., n)` of a literal's decoded @p bytes:
 * a C string literal up to VELO_CG_STR_LIT_MAX bytes, a static byte array
 * past it (velo__long_lit). @p at names the literal for a decline. */
cx_node_t *cg_str_lit(cg_t *cg, const velo_ast_node_t *at, const char *bytes,
                      size_t blen);
/* velo__long_lit: declared ahead of the bodies when the program has text that
 * long (native_has_long_lits), defined with every array after them. */
void emit_long_lit_decl(cg_t *cg);
void emit_long_lit_table(cg_t *cg);

/* Defined in codegen_seq.c. */

/* @ref cg_seq_group (codegen_seq.c) for the full mechanism these implement:
 * evaluation-order sequencing for the C backend, generalised into the
 * default sequencer. */
void cg_arg_temps_fini(cg_t *cg);
const char *cg_arg_temp_new(cg_t *cg, cg_ctype_t ct,
                            const velo_ast_node_t *sdecl,
                            const struct velo_lang_type *ltype);
void cg_arg_temp_emit(cg_t *cg, cx_node_t *pre, cx_node_t *call,
                      const char *name, cx_node_t *value);
cx_node_t *lower_fallible_slot_read(cg_t *cg, uint16_t mod,
                                    const velo_ast_node_t *n, cx_node_t *get);
bool cg_arg_is_const_literal(const velo_ast_node_t *n);
cg_seq_item_t cg_seq_plain(cg_t *cg, uint16_t mod, const velo_ast_node_t *node);
/* The cg_seq_group item of KEY / ELEMENT operand @p key of keyed container
 * node @p c: cg_seq_plain, except under a by-value `T | None` key
 * (keyed_opt_key_type), where it is lowered to the key's optional record. */
cg_seq_item_t cg_seq_key(cg_t *cg, uint16_t mod, const velo_ast_node_t *c,
                         const velo_ast_node_t *key);
void cg_fn_seq_open(cg_t *cg, cx_node_t *fn, uint16_t mod,
                    cg_fn_seq_saved_t *saved);
void cg_fn_seq_drain(cg_t *cg);
void cg_fn_seq_close(cg_t *cg, const cg_fn_seq_saved_t *saved);
/* The temp a flat chain lowering already assigned @p n to (the chain seam:
 * the spine node below the one lowering, or an `in` container), or NULL. */
const char *cg_chain_temp_of(const cg_t *cg, const velo_ast_node_t *n);

bool cg_seq_group(cg_t *cg, const velo_ast_node_t *at, cg_seq_item_t *items,
                  size_t n, cx_node_t **out_pre);
cx_node_t *cg_seq_finish(cg_t *cg, cx_node_t *pre, cx_node_t *seq);
/* THE MUTATOR GUARD: a native mutator (`xs.append(v)`, a set add, a shared
 * store) whose operand faults must not run on the operand's zero default, as
 * the VM's mutator never does. Bracket the operand sequencing with
 * cg_seq_guard_begin / cg_seq_guard_end and finish with
 * cg_seq_finish_guarded: when an operand may fault it is hoisted into a temp
 * and the call becomes `*velo__err == VELO_SUCCESS ? (void)(call) : (void)0`.
 * The call must be void-valued (a statement). */
typedef struct cg_seq_guard_saved {
    bool active;
    bool hit;
} cg_seq_guard_saved_t;
cg_seq_guard_saved_t cg_seq_guard_begin(cg_t *cg);
bool cg_seq_guard_end(cg_t *cg, cg_seq_guard_saved_t saved);
cx_node_t *cg_seq_finish_guarded(cg_t *cg, cx_node_t *pre, cx_node_t *seq,
                                 bool guarded);
/* The guard for a statement-BLOCK store (`xs[i] = v`) that evaluates its
 * operands into named temps itself: true when any of @p nodes may fault, so
 * the block wraps its final write in `if (*velo__err == VELO_SUCCESS)`. */
bool cg_seq_operands_may_fault(const cg_t *cg,
                               const velo_ast_node_t *const *nodes, size_t n);
bool cg_binary_excludes_seq(const velo_ast_node_t *n);
bool cg_seq_default_group(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                          cx_node_t *out_values[], size_t cap,
                          size_t *out_count, cx_node_t **out_pre);
bool cg_seq_call_default(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                         const velo_ast_node_t *const nodes[], size_t cnt,
                         cx_node_t *out_values[], cx_node_t **out_pre);

#endif /* VELO_LANG_CODEGEN_EXPR_INTERNAL_H */
