/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_types_internal.h
 * @brief C backend seam: static types to native C types.
 *
 * Generic substitution (tsubst_*), struct instantiation and the
 * monomorphization caps (codegen_types.c), native C type spelling and binding
 * ctypes (codegen_types_ctype.c), function values and closures
 * (codegen_types_closure.c), the per-frame identifier tables
 * (codegen_types_frame.c); the static-type -> ctype
 * mapping (codegen_ctype.c); per-shape equality/copy/typedef emission for
 * error unions (codegen_eq.c), tuples (codegen_eq.c, codegen_eq_tuple.c) and
 * nested containers (codegen_eq_nest.c). Map of every seam: codegen_internal.h.
 */

#ifndef VELO_LANG_CODEGEN_TYPES_INTERNAL_H
#define VELO_LANG_CODEGEN_TYPES_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h> /* FILE (cg_mangle_sink_t) */

#include "velo/lang/ast.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/token.h" /* velo_token_kind_t (native_binop) */

/* Max distinct monomorphized instantiations of one generic (no silent
 * truncation — collect returns -1 and the program declines). Load-bearing for
 * METHODLESS generic STRUCTS only (generic tasks and methodful generic
 * structs are front-end cloned and never reach the inst collectors). MUST
 * equal the checker's TC_MAX_TASK_INSTS: record_struct_inst REJECTS a
 * methodless generic used at more, which is what lets every ≤cap program
 * lower (16 vs the checker's 64 once let a 17-instantiation program
 * type-check and then fail to emit). The checker's count is structural — a
 * conservative over-approximation of arg_differs' erasure-aware identity —
 * so it can only reject earlier than this cap, never admit past it.
 * Declared here (rather than codegen.c, its original home) because both
 * codegen_types.c's own struct-instantiation collectors and codegen_struct*.c's
 * / codegen_program.c's emitters size `insts[]` arrays with
 * it. */
#define VELO_CG_MAX_INSTS 64

/* One generic type-parameter binding (struct_inst_subst fills an array of
 * these; tsubst_bind/tsubst_restore push/pop the active substitution). Full
 * definition here (not just a forward declaration) because both codegen.c
 * and codegen_struct*.c declare `struct tsubst_entry sub[2]` locals — an array
 * needs the complete type, not merely a pointer to it. */
struct tsubst_entry {
    const velo_ast_node_t *tvar;     /* the [T] parameter IDENT (sdecl->c item —
                                        struct-side only now) */
    const struct velo_lang_type *to; /* the concrete type bound to it */
};
/* tsubst_bind's saved state, restored by tsubst_restore — opaque to every
 * caller (they only ever round-trip it), but a stack LOCAL of this type
 * needs the full definition, so it lives beside struct tsubst_entry rather
 * than staying an opaque pointer. */
typedef struct {
    const struct tsubst_entry *sub;
    int n;
} tsubst_saved_t;
/* THE FRAME'S MEMBERS A SYNC body
 * allocates a real C variable per (name, identity) through codegen_alloc.c's
 * cg_alloc_bind/use/spelling engine. The two FRAMES -- an
 * ASYNC task's struct and a lazy GENERATOR's step struct -- persist their
 * locals across a park / a yield and are declared BEFORE their body is
 * built (the struct must be complete before any run_fn or step fn that
 * mints it), so they cannot mint allocations while walking. They get the
 * same answer instead from a PURE collection over the whole body: one
 * member per distinct identity class (local_decl_represents) a name is ever
 * bound at -- a param, a LET/ASSIGN/FOR binding, a select-CASE capture, a
 * match-arm CAPTURE -- in visit_block_bindings' fixed walk order. Every
 * reader (the struct declaration, the C-local declaration and restore, the
 * persist before a park/yield, the poison of a dead generator local, and
 * every write and read site) calls it independently and cannot disagree.
 *
 * An occurrence resolves by its OWN identity, never by a walk position: a
 * write by the binding's identity (cg_alloc_bind's frame mode, the capture
 * sites, the generator's loop-variable sites), a read by the type the
 * checker stamped on THAT node (rtype; a lambda's capture site by the
 * capture plan's type). The checker's flow typing guarantees a read sees
 * exactly one type, the identity of the binding that reaches it -- the
 * same fact the SYNC engine's path-current table encodes, and the reason
 * this needs no save/restore/merge walk. A read whose stamp names no
 * collected identity is declined at the gate (cg_frame_local_ok). */
#define CG_FRAME_MAX_IDENTS 8
struct cg_frame_idents {
    /* idents[0] is always the BASE identity (ordinal 1, native_local_type's
     * answer for the name -- the bare member); idents[1..count-1] are the
     * further-distinct identities, ordinal 2, 3, ..., each its OWN member,
     * spelled `<name>___R___<ordinal>` (cg_frame_member_spelling). */
    struct local_ident idents[CG_FRAME_MAX_IDENTS];
    int count;
    /* True when the name needed more than CG_FRAME_MAX_IDENTS distinct
     * members -- unreached by any known program; the gate declines the
     * declaration rather than silently drop an identity
     * (cg_frame_local_ok). */
    bool overflow;
};

/* Any fallible (`-> T ! E`) task or struct method in the program — the
 * error-union machinery (cgproto + velo_cgeu_* typedefs) emits only then. */
/* The fallible-builtin FAMILIES, each with its own union type (the union
 * exists at call sites only; any one call's rtype serves per family). */
enum builtin_eu_family {
    EU_FAM_OPEN,       /* File ! IoError */
    EU_FAM_SOCKET,     /* Socket ! IoError (connect/listen) */
    EU_FAM_INT,        /* int ! ValueError (int(s)) */
    EU_FAM_FLOAT,      /* float ! ValueError (float(s)) */
    EU_FAM_SOCK_READ,  /* str ! IoError (sock_read, also the
                          bytes ! IoError of sock_read_bytes --
                          ONE C union, the ctype-keyed name) */
    EU_FAM_SOCK_WRITE, /* int ! IoError (sock_write, and
                          sock_write_bytes): the typedef only, every write
                          is a park (emit_async_socket_write_park_into) */
    EU_FAM_DECODE, /* str ! ValueError (b.decode() on a RUNTIME receiver, the
                      per-program velo_cgdecode_eu wrapper,
                      emit_decode_eu_wrapper) */
    EU_FAM_CHARS,  /* List[char] ! ValueError (s.chars() on a RUNTIME receiver,
                      the per-program velo_cgchars_eu wrapper,
                      emit_chars_eu_wrapper) */
    /* The five `tls` bespoke operations. They are FAMILIES
     * for exactly the reason the four above are: their union exists at CALL
     * SITES ONLY. A `@native` declaration carries NO `rtype` (measured -- it is
     * NULL on a body-less decl), so the decl scan below cannot find these, and
     * without a family the `velo_cgeu_*` typedef is never emitted and the
     * generated C does not compile ("unknown type name
     * 'velo_cgeu_str_TlsError_1'" -- reproduced, from an `--emit-c` that exited
     * 0). Unlike the four above they need NO per-program `_eu` WRAPPER: the
     * union is built inline by emit_async_tls_park, which is a bespoke state
     * machine already. */
    EU_FAM_TLS_ACCEPT,
    EU_FAM_TLS_CONNECT,
    EU_FAM_TLS_HANDSHAKE,
    EU_FAM_TLS_READ,
    EU_FAM_TLS_WRITE,
    EU_FAM_READ_INTO, /* int ! IoError (fs.read_into, the per-program
                         velo_cgread_into_eu wrapper,
                         emit_read_into_eu_wrapper) */
    EU_FAM_COUNT
};
/* The longest function-signature mangle the registry admits (a longer one
 * is not native: fn_sig_mangle refuses, so the typedef is never minted). */
#define VELO_CG_FNSIG_MANGLE_MAX 512
/* One function-signature registry entry (cg_t.fnsigs). */
struct cg_fnsig {
    const struct velo_lang_type *type; /* a recorded FUNC type, borrowed */
    char *mangle;                      /* owned; the typedef's name tail */
};

/* Defined in codegen_types_ctype.c and codegen_types_frame.c. */
cg_ctype_t param_ctype(const cg_t *cg, const velo_ast_node_t *param);
/* The module a bound call ARGUMENT lowers in: @p caller_mod for an argument the
 * call site wrote, but @p callee's module when @p arg IS @p param's DEFAULT
 * expression (`arg == param->b`), because a default is the CALLEE's code and
 * names the callee's module-local symbols.
 *
 * A NAMED PREDICATE because this axis has SEVEN readers and they must agree by
 * construction, not vigilance — THREE of them had drifted by 2026-08-23, and
 * every gate/emitter PAIR below must answer alike or the gate reasons about a
 * different expression than the emitter lowers:
 *   1. the eager user-task call's bound-arg loop   (codegen_expr_call.c,
 * EMITTER)
 *   2. its gate                                         (codegen_gate.c, GATE)
 *   3. the lazy generator's pull-site binder
 *      (cg_gen_fill_params)                             (codegen_async_gen.c)
 *   4. its gate                                    (codegen_gate_stmt.c, GATE)
 *   5. the bare `-> None` complex-extern dispatch
 *      (emit_async_complex_dispatch)                    (codegen_async_await.c)
 *   6. the struct ctor's field defaults            (codegen_struct.c)
 *   7. spawn / sync-call-to-async, which needs no switch — THREE arity fences
 *      decline unless every parameter is explicitly supplied: native_spawn_ok
 *      (spawn), and call_to_async_ok's two (the sync-call-to-async form and
 *      the runtime="complex" binding form). Note reader 5's shape,
 *      stmt_is_complex_none_call, has NO such fence, which is why it is a
 *      reader in its own right rather than covered here.
 * Readers 1, 2 and 5 lowered or gated defaults in the CALLER's module until
 * 2026-08-23. Reader 1's failure is SILENT, not a compile error: an importer
 * with a same-named symbol binds its own (measured — native 99 where the VM
 * says 7), which is the backend-divergence class this repo pays most for.
 * Reader 2's was an over-decline (a lib default naming a lib-local helper the
 * app never declares declined to lower at all) — safe, but exactly the class
 * examples_lower_natively exists to catch.
 *
 * A METHOD call binds like a task call (readers 1 and 2 read it with the
 * method as @p callee); a protocol-dispatch call never takes the switch,
 * because a protocol slot declares no default.
 *
 * The VM's twin is compile_bound_args's cur_mod switch (compiler.c); the two
 * must give the same answer or the backends disagree. */
uint16_t bound_arg_mod(const velo_ast_node_t *param, const velo_ast_node_t *arg,
                       const velo_ast_node_t *callee, uint16_t caller_mod);
cg_ctype_t native_local_type(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *task, const char *name,
                             uint32_t len, const velo_ast_node_t **sdecl_out,
                             const struct velo_lang_type **type_out);
/* Populate @p out for @p name inside frame @p decl (an async task or a lazy
 * generator) -- see the struct's own doc. */
void cg_frame_collect_idents(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *decl, const char *name,
                             uint32_t len, struct cg_frame_idents *out);
/* The 1-based ordinal @p want resolves to among @p all's collected
 * identities, or 0 when none represents it (the caller's drift: the gate
 * admits only reads and writes whose identity was collected). */
int cg_frame_ordinal(const struct cg_frame_idents *all,
                     const struct local_ident *want);
/* The member spelling for @p ordinal (1 = the bare name, matching
 * cg_alloc_spelling's identical rule for a SYNC (name, identity) C
 * variable's ordinal 1 -- the two engines share the SAME mangle suffix,
 * VELO_MANGLE_JOINT_REBIND). */
cx_node_t *cg_frame_member_spelling(cg_t *cg, const char *name, uint32_t len,
                                    int ordinal);
/* The spelling of the member of @p name, in the frame being emitted
 * (cg->frame_decl), that identity @p want lives in: the bare name when the
 * name has one member; a cg_fail (and the bare name) when @p want names no
 * collected identity. THE ONE RESOLUTION every frame write and read site
 * reaches -- cg_alloc_bind's frame mode (every LET/ASSIGN/FOR/capture
 * store), cg_alloc_use_typed (the IDENT read, a `+=` target, a lambda's
 * capture site), and cg_frame_bind_spelling (the generator loop-variable
 * sites and every park bind target). */
cx_node_t *cg_frame_spelling(cg_t *cg, const char *name, uint32_t len,
                             const struct local_ident *want);
/* cg_frame_collect_idents for @p name in the frame being emitted
 * (cg->frame_decl, which must be set), memoized per frame:
 * the one copy the per-occurrence sites read -- cg_frame_spelling,
 * cg_alloc_bind's frame mode and the persist before a park. The answer is
 * read at once: a question about ANOTHER frame recycles the memo. */
const struct cg_frame_idents *cg_frame_idents_of(cg_t *cg, const char *name,
                                                 uint32_t len);
/* cg_frame_spelling for binding @p b of @p name, at the identity @p b gives
 * it (a LET/ASSIGN/FOR binding's, a select or match capture's) -- a write
 * site the frame resolves by its own binding. Every PARK bind target too:
 * an await / sync-call-to-async / recv / socket / tls bind, a
 * select capture, a resumable loop's variable (codegen_async_park.c's
 * park_dest, codegen_async_loop.c's async_loop_var). */
cx_node_t *cg_frame_bind_spelling(cg_t *cg, const velo_ast_node_t *b,
                                  const char *name, uint32_t len);
/* The 1-based ordinal of the member binding @p b of a name (whose members
 * are @p all) writes -- 1 for a one-member name or an untyped capture, 0 for
 * an identity @p all did not collect (drift). cg_frame_bind_spelling's and
 * cg_frame_bind_type's one resolution, and the generator's per-member keep
 * (a range loop's cursor keeps the member of its FOR's binding). */
int cg_frame_bind_ordinal(const cg_t *cg, const struct cg_frame_idents *all,
                          const velo_ast_node_t *b, const char *name,
                          uint32_t len);
/* The C TYPE of the member binding @p b of @p name writes in frame @p decl
 * -- the type twin of cg_frame_bind_spelling, resolved by the
 * SAME ordinal: native_local_type's base answer when the name has one
 * member, @p b binds the base one, or @p b is NULL; else the collected
 * identity of @p b's member. Read by every park emitter that types its
 * destination (the await park, the select capture) and by
 * collect_region_slot_walk's by-ref classification, so a park result is
 * read, spelled and slotted at one identity. Not memoized (it takes a const
 * cg and an explicit @p decl, since the region-slot pass runs outside a
 * frame): one body walk per call, at park sites only. */
cg_ctype_t cg_frame_bind_type(const cg_t *cg, uint16_t mod,
                              const velo_ast_node_t *decl,
                              const velo_ast_node_t *b, const char *name,
                              uint32_t len, const velo_ast_node_t **sdecl,
                              const struct velo_lang_type **ltype);
/* The local identity of type @p t (resolved; NULL gives CT_INT's): the
 * `want` a read site hands cg_frame_spelling -- an IDENT's stamped rtype, a
 * lambda capture plan entry's type. */
struct local_ident cg_type_identity(const struct velo_lang_type *t);
/* The identity of the binding IDENT @p ident reads: its rtype's, except a
 * read that unwraps a `T | None` (velo_ast_read_unwraps) names the
 * optional, built in @p scratch (which must outlive the identity's use). */
struct local_ident cg_ident_identity(const velo_ast_node_t *ident,
                                     struct velo_lang_type *scratch);
/* THE FRAME GATE: can frame @p decl (async task, or lazy
 * generator when @p gen) hold every binding and read of @p name? False
 * when the name needs more than CG_FRAME_MAX_IDENTS members, or when a
 * read's stamp names no collected identity. Every WRITE resolves its own
 * member -- the park binds too (an await / recv / socket /
 * tls / sync-call-to-async bind target, a `target += await`, a resumable
 * loop's variable, a select capture: park_dest / async_loop_var).
 * A `spawn`-bound future name keeps the strict one-identity
 * rule (its member is always a velo_future_t *). Each refusal is a
 * CG_DECLINE naming its own reason.
 * Readers: task_inst_is_native_impl's async-task rule (codegen_native.c) and
 * native_gen_frame_ok (codegen_gate_stmt.c). */
bool cg_frame_local_ok(const cg_t *cg, uint16_t mod,
                       const velo_ast_node_t *decl, bool gen, const char *name,
                       uint32_t len);
cg_ctype_t task_ret_ctype(const cg_t *cg, const velo_ast_node_t *task);
const velo_ast_node_t *task_ret_struct(const cg_t *cg,
                                       const velo_ast_node_t *task);
const struct velo_lang_type *task_ret_type(const velo_ast_node_t *task);
/* Defined in codegen_types_ctype.c (its natural home beside emit_native_zero
 * and the rest of the per-ctype native-representation emitters); declared here
 * because codegen_eq_tuple.c's emit_tuple_container_eq and codegen_eq_nest.c's
 * emit_native_nested_container_eq call it for a nested scalar field. */
void emit_native_type(cg_t *cg, uint16_t mod, cg_ctype_t ct,
                      const velo_ast_node_t *sdecl,
                      const struct velo_lang_type *inst);
/* Defined in codegen_types_ctype.c (task_ret_type's own OUT-param-aware twin);
 * declared here because codegen_eq.c's per-shape typedef emitters read an
 * extern function's declared return type the same way task_ret_type does for a
 * task. */
const struct velo_lang_type *extern_velo_ret_type(const velo_ast_node_t *fn);
/* Defined in codegen_types.c. */
bool struct_is_multi(const cg_t *cg, const velo_ast_node_t *sdecl);
/* Does @p t, at any depth, mention no type variable? */
bool type_is_concrete(const struct velo_lang_type *t);
/* @p t with every variable the active bind resolves substituted at every
 * depth, unchanged when already concrete. A bind's target must be this: a
 * type argument still naming a variable resolves against the wrong bind
 * (`L[T]`'s T under L's own), or defines the variable by itself. */
const struct velo_lang_type *tsubst_deep(const struct velo_lang_type *t);
/* Free tsubst_deep's copies, at the end of one program's code generation. */
void tsubst_deep_fini(void);
void emit_struct_cname(cg_t *cg, const velo_ast_node_t *sdecl,
                       const struct velo_lang_type *inst);
void emit_copy_cname(cg_t *cg, const velo_ast_node_t *sdecl,
                     const struct velo_lang_type *inst);

/* Struct instantiation / generic substitution — defined in
 * codegen_types.c beside struct_inst_subst and g_tsubst; codegen_struct*.c's
 * struct copy/dict/set/dispatch emitters bind and read the same substitution.
 */
tsubst_saved_t tsubst_bind(const struct tsubst_entry *sub, int n);
void tsubst_restore(tsubst_saved_t saved);
void tsubst_assert_unbound(void);
/** Does the active substitution bind at least one type variable? A bind of
 *  zero entries is stored as unbound. */
bool tsubst_bound(void);
bool native_pattern_lit_dead(const velo_ast_node_t *pat);
/** Is or-pattern alternative @p alt a dead literal (native_pattern_lit_dead:
 *  a cross-enum member, a str-vs-number literal, or `None` over a scalar the
 *  checker narrowed out of its `T | None`)? It contributes no test, so its live
 * siblings lower alone, as the VM folds it. Read by the scalar, str and enum
 * pattern gates (codegen_gate_pattern.c) and by lower_int_pattern_cond and
 *  lower_str_pattern_cond. */
bool native_or_alt_dead(const velo_ast_node_t *alt);
/** Whether @p arm is a dead literal arm: a literal /
 *  or-of-literals pattern over a subject type no scalar equals (a clone's
 *  container) or of the other class (`case 5:` over a str).
 *  Read by the sync, async and generator match gates and by the emitters
 *  (lower_native_match, emit_goto_match_arm_test), which skip its test. */
bool native_match_arm_dead(const velo_ast_node_t *arm);
/** Is @p pat a `None` literal pattern (`case None:`)? Over a struct, sum or
 *  protocol subject it tests the object pointer against NULL and binds
 *  nothing. Read by native_any_pattern_ok (the gate) and by the struct-subject
 *  arm emitters (lower_struct_arm_cond, lower_struct_arm_binds,
 *  struct_subj_alt_cond, struct_subj_alt_binds). */
bool pattern_is_none_literal(const velo_ast_node_t *pat);
/** Is @p pat a `None` literal at a nested position (a struct field, tuple
 *  position, list element or mapping value) whose type holds None: a struct,
 *  sum or protocol (the checker's stamp on the pattern)? The gate's one
 *  question; lower_none_value_test is the emitters'. Read by native_or_pos_ok,
 *  native_seq_pattern_ok, native_dict_pattern_ok and native_pat_fields_ok. */
bool native_none_pos_ok(const velo_ast_node_t *pat);
/** The pattern half of native_match_arm_dead (the goto machines' arm test
 *  holds the pattern, not the arm). */
bool native_match_pat_dead(const velo_ast_node_t *pat);
int struct_inst_subst(const velo_ast_node_t *sdecl,
                      const struct velo_lang_type *inst,
                      struct tsubst_entry *out);
/** Whether struct decl @p sd declares type parameters. A per-instantiation
 * CLONE does not, which is why ctype_of_type admits it. Readers:
 * tuple_container_elem_ok and ctype_of_type's set and dict arms
 * (codegen_ctype.c), the struct gates and copy walkers in codegen_native.c,
 * codegen_native_boundary.c, codegen_copy.c, codegen_program.c and
 * codegen_struct*.c, struct_is_multi, struct_single_inst and
 * struct_emits_nothing (codegen_types.c), tuple_pos_struct_rec
 * (codegen_eq.c), local_decl_represents (codegen_types_frame.c) and
 * native_expr_ok's constructor arm. */
bool struct_decl_is_generic(const velo_ast_node_t *sd);
/** Whether struct instance types @p a and @p b are different C structs:
 * arg_differs' answer, the one the specialization count and its mangled name
 * agree on (`Box[str]` and `Box[int]` share a methodless generic's sdecl but
 * not a C type). Reader: local_decl_represents (a local's identity). */
bool struct_insts_differ(const struct velo_lang_type *a,
                         const struct velo_lang_type *b);
/** Whether recorded type @p t holds an `any` at any depth, signature positions
 * included: an unbound type parameter that leaked into a stamp. One answer for
 * the gate and the registry: native_expr_ok's constructor arm declines such an
 * argument by name, and fn_pos_native refuses the position, so fn_sig_register
 * cannot mint an `(any) -> int` typedef and fn_type_native says not native. */
bool type_mentions_any(const struct velo_lang_type *t);
cg_ctype_t field_ctype(const cg_t *cg, const velo_ast_node_t *sdecl,
                       const struct velo_lang_type *inst,
                       const velo_ast_node_t *f);
const velo_ast_node_t *field_struct(const cg_t *cg,
                                    const velo_ast_node_t *sdecl,
                                    const struct velo_lang_type *inst,
                                    const velo_ast_node_t *f);
const struct velo_lang_type *field_type(const velo_ast_node_t *sdecl,
                                        const struct velo_lang_type *inst,
                                        const velo_ast_node_t *f);
int collect_struct_insts(const cg_t *cg, const velo_ast_node_t *sdecl,
                         const struct velo_lang_type **insts);
const struct velo_lang_type *struct_single_inst(const cg_t *cg,
                                                const velo_ast_node_t *sdecl);
bool struct_emits_nothing(const cg_t *cg, const velo_ast_node_t *sdecl);
/* Defined in codegen_types_ctype.c. The comprehension that builds @p n, or
 * NULL: @p n itself, or a multi-`for` one's outermost level under its
 * `_flatten` joins (velo_prelude_call_is_flatten), their count in *@p flat (0
 * for a plain one; @p flat may be NULL). Each joined level's element is the
 * next level, so every level runs as one nested loop into the one destination.
 */
const velo_ast_node_t *cg_comp_of(const velo_ast_node_t *n, size_t *flat);
/* The most joins a multi-`for` comprehension lowers natively with: one bit
 * per level in the emitter's filter mask (the parser binds at most 64 names,
 * so at most 64 levels). */
#define CG_COMP_MAX_JOINS 63
/* Defined in codegen_types_ctype.c, codegen_types_closure.c and
 * codegen_types_frame.c. */
bool task_is_generic(const velo_ast_node_t *task);
cg_ctype_t binding_ctype(const cg_t *cg, const velo_ast_node_t *b,
                         const velo_ast_node_t **sdecl_out,
                         const struct velo_lang_type **type_out);
const velo_ast_node_t *param_struct(const cg_t *cg,
                                    const velo_ast_node_t *param);
void register_closures(cg_t *cg);
void cg_closure_registry_fini(cg_t *cg);
bool program_has_any_param(const cg_t *cg);
bool program_has_sum_decl(const cg_t *cg);
/* The struct/enum declaration a checked type names (through any generic
 * substitution), or NULL. The gate and the emitter both reach a struct ctor's
 * fields — and each omitted field's default module — through this one helper,
 * so they cannot drift. */
const velo_ast_node_t *nominal_decl(const struct velo_lang_type *t);
const velo_ast_node_t *expr_struct(const velo_ast_node_t *n);
/* When a value @p rhs of ctype CT_STRUCT goes into a slot of ctype @p target
 * that is the tagged pointer (protocol / sum), the struct it widens from (its
 * tag is that struct's index), else NULL. Read by lower_native_expr_to
 * (codegen_expr.c) and by the `return f() !` ok-wrap (codegen_stmt_lower.c). */
const velo_ast_node_t *cg_struct_widens_to_cgproto(cg_ctype_t target,
                                                   const velo_ast_node_t *rhs);
/* The active generic substitution (g_tsubst, a codegen_types.c file static). */
const struct velo_lang_type *tsubst_resolve(const struct velo_lang_type *t);
/* THE ONE NATIVE FUNCTION-TYPE PREDICATE: true when @p t
 * is a recorded function type whose every parameter and return ctype lowers
 * (ct_is_native, excluding a fallible / None return and the untyped
 * CT_OTHER) and whose signature is in the registry (fn_sig_index >= 0).
 * READ BY: the gate's IDENT / ATTR task-as-value arms (via
 * task_value_native), its LAMBDA arm, its call-through-value arm, the
 * capture check in the LAMBDA arm (a function-typed capture), and -- the
 * emitter side -- emit_native_type's CT_FUNC arm asserts the same fact
 * before spelling the typedef name. */
bool fn_type_native(const cg_t *cg, const struct velo_lang_type *t);
/* The registry index of function type @p t (by mangle), or -1. */
int fn_sig_index(const cg_t *cg, const struct velo_lang_type *t);
/* task_value_native's reason: the decline text (static) when
 * task @p t read at @p use cannot be a native function value, NULL when it
 * can -- the ONE copy of the rule, task_value_native being its boolean. */
const char *task_value_decline_reason(const cg_t *cg,
                                      const velo_ast_node_t *use,
                                      const velo_ast_node_t *t);
/* THE FUNCTION-VALUE SLOT RULE: a function value @p value
 * is stored into a slot of recorded type @p slot only when the slot's
 * signature IS the value's (the same registry entry). The checker's TY_FUNC
 * assignability was contravariant / covariant -- an `(int) -> int` value fit
 * an `(int) -> float` slot, a struct-returning one a sum-returning slot --
 * but the two are different C pairs, and no adapter exists before S3/S5.
 * The checker is INVARIANT (`any` positions aside), so this
 * is a belt: it still decides by registry entry, which is the C pair.
 * True for a non-function value. READ BY fn_value_slot_decline (every gate
 * site a value enters a typed slot: LET (annotated), ASSIGN (a local / field
 * target), RETURN, a user-task or method call argument, a struct-constructor
 * argument) and by a conditional's arms (cond_arm_ctype_ok). */
bool fn_value_fits_slot(const cg_t *cg, const struct velo_lang_type *slot,
                        const velo_ast_node_t *value);
/* fn_value_fits_slot as a decline reason: NULL when @p value fits @p slot;
 * else the name-cap reason when either signature's mangle is past
 * VELO_CG_FNSIG_MANGLE_MAX, else @p wider (the site's own wording). READ BY
 * the slot-rule gate sites: LET, ASSIGN and RETURN (codegen_gate_stmt.c), a
 * constructor field, a method argument and a task argument (codegen_gate.c). */
const char *fn_value_slot_decline(const cg_t *cg,
                                  const struct velo_lang_type *slot,
                                  const velo_ast_node_t *value,
                                  const char *wider);
/* Is @p t a function type that lowers in every position yet whose signature
 * mangle is past VELO_CG_FNSIG_MANGLE_MAX (so no registry entry can exist)? */
bool fn_sig_past_cap(const cg_t *cg, const struct velo_lang_type *t);
/* fn_type_native as a decline reason: NULL when @p t lowers natively; else the
 * name-cap reason when its mangle is past VELO_CG_FNSIG_MANGLE_MAX, else
 * @p wider (the site's own wording). READ BY every gate site that declines a
 * function type through fn_type_native (parameter, return and field slots,
 * lambdas, calls through a value, a task read as a value). */
const char *fn_type_decline(const cg_t *cg, const struct velo_lang_type *t,
                            const char *wider);
/* The recorded type of parameter @p p: its own stamp, else its ANNOTATION's
 * (a protocol method signature's parameters are never checked as a body's,
 * so only the annotation node carries the type -- the same read param_ctype
 * makes). The one accessor every function-value site reads a parameter's
 * type through: the slot rule, the thunk head, the
 * dispatch stub. */
const struct velo_lang_type *param_type(const velo_ast_node_t *p);
/* True when @p n is a call through a function value whose argument list
 * matches the callee type position by position (arity, no kwargs, each
 * argument's ctype -- and struct decl -- equal to the parameter's, or a struct
 * into a sum / protocol parameter, which the emitter wraps): the shapes the
 * typed call `velo_cgcall_<m>(ctx..., f, args)` lowers. Read by the gate's call
 * arm and asserted by the emitter's. */
bool call_value_args_match(const cg_t *cg, const velo_ast_node_t *n);
const char *native_binop(velo_token_kind_t op);
/* the int_ops.h wrapping helper for an int64 `+ - *` / `+= -=`,
 * and the three predicates naming the sites that route through it (doc at the
 * definitions, codegen_types_ctype.c). */
const char *cg_int_wrap_fn(velo_token_kind_t op);
bool cg_binary_int_wraps(const velo_ast_node_t *n);
bool cg_binary_int_wraps_shape(const velo_ast_node_t *n);
bool cg_unary_int_wraps(const velo_ast_node_t *n);
bool cg_assign_int_wraps(const velo_ast_node_t *n, cg_ctype_t slot_ct);
/* the checked helper / raw infix of the other compound stores, and
 * the `+= -=` subset the await / recv park binds admit (codegen_types_ctype.c).
 */
const char *cg_compound_checked_fn(const velo_ast_node_t *n, cg_ctype_t slot_ct,
                                   bool *threads_err);
char cg_compound_c_op(velo_token_kind_t op);
const char *cg_compound_infix(velo_token_kind_t op);
bool cg_park_augassign(velo_token_kind_t op);
int lambda_index(const cg_t *cg, const velo_ast_node_t *lam);
const struct velo_lang_capture_set *cg_lambda_caps(const cg_t *cg,
                                                   const velo_ast_node_t *lam);
/* A FORWARDING lambda (docs/function-effects-design.md section 8.2): lambda
 * @p li's body is one call of a task with a body (not a generator, not an
 * `@extern`, plain positional parameters, every one supplied) whose every
 * argument is a bare name, each of the lambda's parameters exactly once and
 * the rest its captures. Returns that call (and its task through @p callee),
 * else NULL. A call through a value whose record holds such a lambda spawns
 * the task directly, the lambda's body standing for the spawn's arguments. */
const velo_ast_node_t *lambda_forward_call(const cg_t *cg, int li,
                                           const velo_ast_node_t **callee);
/* The lambda parameter index argument name @p a names, or -1. */
int lambda_arg_param(const velo_ast_node_t *lam, const velo_ast_node_t *a);
/* THE SPAWN ENTRY of a function value's record (`velo__spawn`): 0 for a
 * value whose call cannot wait (it runs in place through its `fn`), else a
 * program-unique arm id -- a forwarding lambda (@p li >= 0) whose task
 * parks, or a parking task read as a value (@p vi, with @p li < 0). Read by
 * the record's mint and static definition (emit_closure_helpers) and by the
 * dispatch switch of a call through a value (fnval_call_arms). */
int fnval_spawn_id(const cg_t *cg, int li, int vi);
/* Is this a library or module unit? Its records may reach another unit,
 * whose dispatch numbers spawn entries its own way, so it mints no record
 * with one: a parking value declines there by name. */
bool fnval_unit_is_separate(const cg_t *cg);
/* One arm of a call through a function value that can wait: the CHILD task
 * spawned, the CALL that binds its arguments (the forwarding lambda's body,
 * or the call through the value itself for a task value), the lambda index
 * (-1 for a task value) and the spawn id the record carries. */
typedef struct cg_fnval_arm {
    const velo_ast_node_t *child;
    const velo_ast_node_t *bind_call;
    int lambda;
    int id;
} cg_fnval_arm_t;
/* The arms of CALL @p call through a function value: every registered value
 * of the callee's signature whose effects fit the callee type's and whose
 * call waits (its task is async_eff), or with @p candidates every such value
 * whether it waits or not (the async closure's raw edges, built before
 * async_eff is known). Fills @p out up to @p cap; returns the full count. */
size_t fnval_call_arms(const cg_t *cg, const velo_ast_node_t *call,
                       cg_fnval_arm_t *out, size_t cap, bool candidates);
/* Is @p n a call through a function value that can wait natively (some arm
 * exists)? THE shape test: node_is_async_user_call reads it, so the whole
 * sync-call-to-async pipeline (gates, the park hoist, the walkers' roots,
 * the park count) treats it as a parking call. */
bool node_is_fnval_async_call(const cg_t *cg, const velo_ast_node_t *n);

/* Can the declaration @p decl produces represent @p later's value? (The
 * DIRECTIONAL reuse question the doc comment on struct local_ident spells
 * out.) Also used by the rebind probes in codegen_types_frame.c. */
bool local_decl_represents(const struct local_ident *decl,
                           const struct local_ident *later);

/* Defined in codegen_types.c, codegen_types_ctype.c and codegen_types_frame.c.
 */
void emit_ctor_cname(cg_t *cg, const velo_ast_node_t *sdecl,
                     const struct velo_lang_type *inst);
void struct_suffix_str(char *buf, size_t cap, cg_t *cg,
                       const struct velo_lang_type *inst);
/* struct_suffix_str for a gate: a name past @p cap answers false and fails
 * nothing, so a const query can decline. */
bool struct_suffix_buf(const cg_t *cg, const struct velo_lang_type *inst,
                       char *buf, size_t cap);
/* Whether @p ct's fault-edge value (emit_native_zero) is not C's implicit zero
 * (a by-pointer container's singleton, or a tuple). Read by emit_native_zero,
 * emit_struct_fault_init and lower_fault_value_of (codegen_seq.c). */
bool ct_fault_value_nonzero(cg_ctype_t ct);
void emit_native_zero(cg_t *cg, uint16_t mod, cg_ctype_t ct,
                      const velo_ast_node_t *sdecl,
                      const struct velo_lang_type *inst);
/* The BRACE initializer (no `(T)` prefix) of tuple shape @p t's fault-edge
 * record: every position whose fault value is not C's zero
 * (ct_fault_value_nonzero) designated with it -- a container / str position
 * its `velo_cg_oom_*` singleton, a nested tuple its own braces -- so a
 * faulted tuple never hands the next helper of the statement a NULL
 * container. A constant initializer (singleton addresses only),
 * so it also initializes a STATIC. Readers: emit_native_zero's CT_TUPLE arm
 * (behind every faulted call / await / slot read of a tuple, incl.
 * lower_tuple_slot_read_guarded's fallback) and the per-shape `___I___new`'s
 * OOM record (codegen_eq.c). */
void emit_tuple_fault_init(cg_t *cg, uint16_t mod,
                           const struct velo_lang_type *t);
void emit_struct_fault_init(cg_t *cg, uint16_t mod,
                            const velo_ast_node_t *sdecl,
                            const struct velo_lang_type *inst);
bool local_sync_alloc_unsupported(const cg_t *cg, const velo_ast_node_t *task,
                                  const char *name, uint32_t len);

/* Defined in codegen_ctype.c. */
/* The native C type of expression @p n (under the active generic
 * substitution). */
cg_ctype_t ctype_of(const velo_ast_node_t *n);
/* @ref ctype_of_type (codegen_ctype.c): the C type token (`int64_t `, a
 * struct pointer, ...) and the zero-value literal for ctype @p t -- read
 * throughout codegen.c/codegen_eq.c wherever a declarator or an
 * initializer needs one. */
const char *ct_cname(cg_ctype_t t);
const char *ct_zero(cg_ctype_t t);
/* cg_ctype_t classification. */
bool ct_dict_key_ok(cg_ctype_t dict_ct, cg_ctype_t key_ct);
/* Whether @p t is a COMPOSITE key (docs/composite-keys-design.md): a tuple
 * whose every position is an int-like / str / bytes leaf or a nested
 * composite, or a by-value `T | None` over an int-like T. A Set / Dict over
 * one is CT_SET_STRUCT / CT_DICT_STRUCT, keyed through per-key helpers named
 * by keyed_composite_name. */
bool keyed_composite_type(const struct velo_lang_type *t);
/* The C name composite key @p t's helpers are named by, malloc'd (the caller
 * frees; NULL when it has none): an optional's record (opt_cname_buf), or
 * the tuple's (tup_name_alloc), with a uniform
 * tuple's `velo_cgtup` prefix spelled `velo_cgtupl`, so a mixed and a uniform
 * shape that share a tuple name (`Tuple[char, int]`, `Tuple[int, int]`) do
 * not share a helper family (codegen_composite_keyed.c). */
char *keyed_composite_name(const cg_t *cg, const struct velo_lang_type *t);
/* Whether an element of ctype @p vct may be added to / looked up in / removed
 * from native set node @p set: an int-like into a Set[int], a str into a
 * Set[str], the element's own ctype into a struct or composite-keyed set
 * (the checker proved the types agree). The one copy the add / remove /
 * contains gates ask. */
bool ct_set_elem_ok(const velo_ast_node_t *set, cg_ctype_t vct);
/* The key type of keyed container node @p c: a Dict's key, a Set's element
 * (NULL when it has no recorded type). */
const struct velo_lang_type *keyed_key_type(const velo_ast_node_t *c);
/* The key type of keyed container node @p c when it is a by-value `T | None`
 * composite key (docs/composite-keys-design.md), else NULL: every key
 * argument of such a container is lowered to the key's optional record
 * (cg_seq_key) and compared by the gates as CT_OPTIONAL (keyed_arg_ctype). */
const struct velo_lang_type *keyed_opt_key_type(const velo_ast_node_t *c);
/* The C type of key / element type @p kt as a keyed helper's parameter, into
 * @p buf ("struct velo_user_S *", a mixed tuple's "velo_cgtup... ", a uniform
 * tuple's "velo_list_i64 *"): what a literal's key array is an array of
 * (codegen_composite_keyed.c). False when it does not fit. */
bool keyed_key_cdecl(cg_t *cg, const struct velo_lang_type *kt, char *buf,
                     size_t cap);
/* @ref keyed_arg_ctype (codegen_ctype.c): a key / element argument's ctype
 * as its container's gates compare it (a None literal at a `str | None`
 * key is the key's; any key of a by-value `T | None` key is CT_OPTIONAL). */
cg_ctype_t keyed_arg_ctype(const velo_ast_node_t *c,
                           const velo_ast_node_t *arg);

/* A native Set / Dict body: the keyed containers (cgkeyed.h) every removing
 * method (discard, pop, popitem, clear) works over. */
bool ct_is_set_body(cg_ctype_t ct);
bool ct_is_dict_body(cg_ctype_t ct);
bool ct_is_cgproto(cg_ctype_t t);
bool ct_is_handle(cg_ctype_t t);
bool ct_is_int_like(cg_ctype_t t);
bool ct_is_native(cg_ctype_t t);
bool ct_is_ptr(cg_ctype_t t);
bool ct_is_scalar(cg_ctype_t t);
bool ct_slot_storable(cg_ctype_t t);
bool expr_is_none_typed(const velo_ast_node_t *arg);
/* A mixed-type tuple holding a same-typed tuple that
 * tuple_container_position_ok refuses (e.g. a tuple of sums): no native shape.
 */
bool type_is_tuple_holding_uniform_tuple(const struct velo_lang_type *t);
/* The recorded-type half of the classification: bytes vs str under one
 * ctype (its doxygen in codegen_ctype.c is the reader census). */
bool type_is_bytes(const struct velo_lang_type *t);
/* Does a value of this type ride a container's 64-bit slot as a pointer to an
 * arena-minted, IMMUTABLE copy (never the slot's own bits)? True for a
 * heterogeneous CT_TUPLE (its own <tup>_new/deref spelling — the mangled
 * per-shape name), for a sum/protocol (ct_is_cgproto — velo_cgproto_cell/
 * velo_cgproto_slot_get, LG-S2) and for a by-value `T | None` (CT_OPTIONAL
 * — velo_cgopt_<t>___I___cell/___I___slot_get, the 0 slot its None). Named
 * per CLAUDE.md's rule for a condition read at two-or-more sites. Readers
 * (codegen_render.c, codegen_stmt*.c):
 * lower_slot_store, lower_slot_read_open/_close, lower_list_elem_read, and the
 * list index-assign store (lower_native_stmt_body's ASSIGN arm) — the
 * highest-risk mis-cast site, keyed on this predicate BEFORE the ptr/int
 * branch. cg_slot_expr is NOT a reader: it keeps its own separate CT_TUPLE,
 * CT_OPTIONAL and ct_is_cgproto arms. Every reader still branches internally
 * on the kind for its own mint/deref spelling — this predicate only answers
 * "is it a cell at all". */
bool ct_slot_cell(cg_ctype_t t);
/* How a value lands in a stored `T ! E` (a List element, a field): already
 * the union (passed through), one of its errors (a struct of the set, wrapped
 * as the error half), or its ok half (any other value the checker admitted,
 * coerced at the ok half's ctype; for a `None ! E` the None literal or a
 * None-typed call). NONE is a value the checker did not admit: the literal
 * gates decline it and lower_eu_value fails loudly. The ONE answer the gates
 * and lower_eu_value share. */
typedef enum { CG_EU_NONE, CG_EU_UNION, CG_EU_OK, CG_EU_ERROR } cg_eu_role_t;
cg_eu_role_t cg_eu_value_role(const struct velo_lang_type *ut,
                              const velo_ast_node_t *val);
/* Can a slot of this ctype hold a bare `None`? True for a sum/protocol
 * (ct_is_cgproto), a plain STRUCT and a by-value `T | None` (CT_OPTIONAL).
 * A container's element asks container_elem_takes_none, which adds the
 * pointer optionals. See its own doc comment in codegen_ctype.c. */
bool ct_slot_takes_none(cg_ctype_t t);
/* A None-typed CALL into a slot that takes None: lowers
 * as `(call, <the slot's None>)`. See its doc comment in codegen_ctype.c. */
bool none_call_fills_slot(const velo_ast_node_t *rhs, cg_ctype_t slot);
cg_ctype_t ctype_of_type(const struct velo_lang_type *t);
cg_ctype_t annotation_ctype(const cg_t *cg, const velo_ast_node_t *ty);

const velo_ast_node_t *annotation_struct(const cg_t *cg,
                                         const velo_ast_node_t *ty);
/* whether container type @p t (a List / Set / Dict, or a UNIFORM tuple, which
 * is a List at run time) may sit in a heterogeneous tuple POSITION
 * (ctype_of_type's CT_TUPLE whitelist): every key down the type is a LEAF
 * (int / char / float / bool / enum / str / bytes; a Dict key never a float),
 * and every element / value is a leaf, a plain (non-generic, non-`@extern`)
 * struct, a heterogeneous tuple of leaves (IN-TASK only, see
 * tuple_container_position_leaf_only), or, for a List / Dict / uniform-tuple
 * element, another such container. A sum / function / array / generic-struct
 * element keeps the tuple CT_OTHER. Readers:
 * ctype_of_type (the admission), tup_container_token_buf (the namer's belt)
 * and tup_pos_copies (the copy belt). */
bool tuple_container_position_ok(const struct velo_lang_type *t);
/* the COPY-capable subset of tuple_container_position_ok -- every
 * element / value down the type is a LEAF, none a struct or a heterogeneous
 * tuple (a uniform tuple of leaves nests like a List). The shape's
 * `___I___copy` / `___I___copy___I___rec` re-mint a container position only
 * through a runtime dup that knows its elements (tup_pos_flat_dups); a struct /
 * tuple element has none yet, so such a position lowers in-task but is NEVER
 * copied: it fails tup_pos_copies and the crossing / deep copy of its shape
 * declines. Read by tup_pos_flat_dups alone. */
bool tuple_container_position_leaf_only(const struct velo_lang_type *t);

/* Defined in codegen_eq.c and codegen_eq_nest.c. */
bool nest_eq_needed(const struct velo_lang_type *t);
/* The nested-container `==` machinery's element compare; a tuple's
 * leaf-element List / Dict position compares through it too. */
void emit_elem_eq_expr(cg_t *cg, const struct velo_lang_type *elem,
                       const char *a_expr, const char *b_expr);
void emit_nest_eq_once(cg_t *cg, const struct velo_lang_type *t);

/* @ref program_builtin_eu_type (codegen_eq.c; the tuple emitters are in
 * codegen_eq_tuple.c) for the full per-shape
 * equality/copy/typedef-emission machinery these implement: the builtin
 * error-union families, tuples, and nested containers -- the C backend's
 * three boundary-crossing representations that are not a plain struct. */
bool program_has_tls(const cg_t *cg);
/* The unmemoized walk program_has_tls answers from; kept as the oracle the
 * memo is tested against. */
bool program_has_tls_walk(const cg_t *cg);
bool program_has_errunions(const cg_t *cg);
bool program_has_sum_ident_eq(const cg_t *cg);
bool call_is_builtin_eu(const velo_ast_node_t *n, const char *nm);
const struct velo_lang_type *
program_builtin_eu_type(const cg_t *cg, enum builtin_eu_family fam);
void emit_eu_cname(cg_t *cg, const struct velo_lang_type *ut);
void emit_tup_cname(cg_t *cg, const struct velo_lang_type *ut);
void emit_native_tuple_typedefs(cg_t *cg);
/* Tuple @p ut's name as a malloc'd string the caller frees (NULL when a
 * position has no token or the name is too long); defined in codegen_eq.c. */
char *tup_name_alloc(const cg_t *cg, const struct velo_lang_type *ut);
/* Is tuple position @p t a CONTAINER position? Defined in codegen_eq.c. */
bool tup_pos_is_container(const struct velo_lang_type *t);
/* Do two tuple shapes emit the SAME C name: the identity the tuple registry
 * and the error-union registry dedup on. Defined in codegen_eq_tuple.c. */
bool tuple_shapes_same_cname(const cg_t *cg, const struct velo_lang_type *a,
                             const struct velo_lang_type *b);
/* The shared NAME TOKEN of a by-value typedef's component type (codegen_eq.c:
 * the one table velo_cgeu_* / velo_cgtup* / velo_cgopt_* names are built
 * from); false when the type has none. */
bool ct_token_buf(const cg_t *cg, const struct velo_lang_type *t, char *buf,
                  size_t cap);
/* `T | None` (codegen_optional.c): the record's C name `velo_cgopt_<token>`
 * into @p buf (false when the type is no native optional), the streamed
 * spelling, and the per-program typedefs + `___I___eq` helpers. A buffer of
 * VELO_CG_OPT_NAME_BUF holds every name emit_opt_cname spells. */
#define VELO_CG_OPT_NAME_BUF 192
bool opt_cname_buf(const cg_t *cg, const struct velo_lang_type *t, char *buf,
                   size_t cap);
void emit_opt_cname(cg_t *cg, const struct velo_lang_type *t);
void emit_native_optional_typedefs(cg_t *cg);
/* Whether @p t is, or holds in the nesting opt_scan_deep walks, a by-value
 * `T | None` record: such a program gets the typedef family, whose str /
 * cell helpers need the strings header (node_has_native_string). */
bool type_holds_optional_record(const struct velo_lang_type *t);
/* Whether BINARY @p n is an `==` / `!=` with a `T | None` operand: THE
 * condition the expression gate and lower_expr_binary both read. */
bool binary_is_optional_eq(const velo_ast_node_t *n);
/* Whether @p n's recorded type is a `T | None` over a POINTER payload (the
 * payload's own C type, NULL = None; type.h `nullable`). Readers: the
 * optional `==` (binary_is_optional_eq, lower_binary_opt_eq), str()
 * (lower_call_str) and the None-store gate (codegen_gate_stmt.c); print
 * reads the flag through its render descriptor (codegen_render_desc.c
 * rd_intern). */
bool node_is_nullable(const velo_ast_node_t *n);
/* The velo_cgstr_from_* converter `str()` of a by-value `T | None` @p t
 * hands its family's `___I___str` helper, or NULL when its payload has no
 * native text form. Readers: the str() gate (codegen_gate.c) and its
 * emitter (codegen_expr_builtin.c lower_call_str). */
const char *opt_str_converter(const struct velo_lang_type *t);
/* A `match` over a `T | None` subject (docs/optional-design.md DEC-OPT-9).
 * cg_match_opt_subject: is @p subj one? Then its payload's type and ctype
 * (a pointer payload's is the subject's own). cg_opt_arm_takes_whole: does
 * arm pattern @p pat (`_`, a capture of the whole optional) test nothing?
 * The other two shapes are velo_ast_pattern_is_none and
 * velo_ast_pattern_unwraps. Readers: the sync and goto match gates
 * (codegen_gate_stmt.c, codegen_gate_park.c cg_goto_match_arm_ok) and
 * emitters (codegen_stmt_match.c lower_native_match,
 * codegen_async_branch.c emit_goto_match_subject / _arm_test). */
bool cg_match_opt_subject(const velo_ast_node_t *subj,
                          const struct velo_lang_type **payload,
                          cg_ctype_t *pct);
bool cg_opt_arm_takes_whole(const velo_ast_node_t *pat);
/* Is @p pat a bare capture (`case e:`) over a list, tuple or dict subject of
 * ctype @p st? It binds the WHOLE subject (an arm of `T | None` after
 * `case None:` binds the payload), tests nothing, and rides the int arm's
 * bind-then-guard shape. Readers: the sync and goto match gates
 * (native_list_pattern_ok, native_tuple_pattern_ok, native_dict_pattern_ok)
 * and emitters (lower_match_arm_by_ctype, emit_goto_match_arm_test). */
bool cg_match_whole_capture(const velo_ast_node_t *pat, cg_ctype_t st);
/* The ctype a match over @p subj dispatches its arms on: the payload's
 * for a `T | None` subject, else the subject's own. */
cg_ctype_t cg_match_subject_ctype(const velo_ast_node_t *subj);
void cx_emit_nest_cname(cg_t *cg, const cx_node_t *self);
void emit_native_nested_container_eq(cg_t *cg);
void emit_open_eu_wrapper(cg_t *cg, const struct velo_lang_type *ut);
void emit_decode_eu_wrapper(cg_t *cg, const struct velo_lang_type *ut);
void emit_chars_eu_wrapper(cg_t *cg, const struct velo_lang_type *ut);
void emit_conv_eu_wrapper(cg_t *cg, const struct velo_lang_type *ut,
                          bool isint);
struct sock_eu_uses;
void emit_sock_eu_wrappers(cg_t *cg, const struct velo_lang_type *ut);
void emit_sock_read_eu_wrapper(cg_t *cg, const struct velo_lang_type *ut);
void emit_read_into_eu_wrapper(cg_t *cg, const struct velo_lang_type *ut);
bool eu_emits_same_typedef(const cg_t *cg, const struct velo_lang_type *a,
                           const struct velo_lang_type *b);

/* whether container position @p pos of a tuple shape deep-
 * copies in the shape's `___I___copy` / `___I___copy___I___rec` (flat dup, or
 * the minted nested helper; its doc in codegen_eq.c). Readers: both copy
 * emitters (codegen_eq.c) and tuple_crosses_boundary_ok /
 * capture_type_crosses_boundary_ok's tuple arm (codegen_native.c). */
bool tup_pos_copies(const cg_t *cg, const struct velo_lang_type *pos);
/* The `s_<prefix><module><joint><name>` token of a NON-generic struct @p sd
 * into @p buf (codegen_eq.c): the one spelling a tuple shape's name and a
 * minted copy's name (codegen_copy.c) give a struct. */
bool struct_token_buf(const cg_t *cg, const velo_ast_node_t *sd, char *buf,
                      size_t cap);
/* The same token of struct TYPE @p t, its instantiation suffix included: the
 * one spelling emit_ct_token's streamed CT_STRUCT arm writes. */
bool struct_inst_token_buf(const cg_t *cg, const struct velo_lang_type *t,
                           char *buf, size_t cap);
/* tup_cname_buf by SHAPE alone: a struct position needs no boundary copy.
 * For a caller on the struct admission's own stack, which must not re-enter
 * it. */
bool tup_shape_cname_buf(const cg_t *cg, const struct velo_lang_type *tt,
                         char *buf, size_t cap);

/* @ref tuple_position_eq_ok's own doc in codegen_eq.c: whether EVERY position
 * of tuple type @p tt is natively comparable — the shared shape check
 * for the bare-tuple `==` gate, the List/Dict-of-tuples `==` gate, and
 * emit_native_tuple_typedefs's own `eq_ok` decision. */
bool tuple_shape_eq_ok(const struct velo_lang_type *tt);
/* Can the tuple type @p t be a Dict merge's (key, value) pair: two
 * positions, each slot-storable? Read by emit_native_tuple_typedefs (it
 * emits the shape's `pair` helper) and dict_pairs_shape. */
bool tuple_shape_pair_ok(const struct velo_lang_type *t);
/* How the emitted C splits the List @p xs of a Dict merge into pairs: a
 * uniform tuple is a List body (velo_cgdict_pair_of_list), a heterogeneous
 * one its shape's `pair` helper; NONE declines. The gate (codegen_gate.c)
 * and the emitter (lower_call_dict_bulk) both ask it. */
typedef enum cg_dict_pairs {
    CG_DICT_PAIRS_NONE,
    CG_DICT_PAIRS_UNIFORM,
    CG_DICT_PAIRS_SHAPE
} cg_dict_pairs_t;
cg_dict_pairs_t dict_pairs_shape(const velo_ast_node_t *xs);
/* is a VALUE of type @p t natively equality-comparable — the ONE
 * predicate the container `==`/`!=` gate arm (codegen_gate.c) asks for a
 * List/Dict's element/value, generalizing tuple_shape_eq_ok (reused here for
 * a TUPLE element) to a List/Dict element that is ITSELF a List or Dict, to
 * any depth: List[List[int]], Dict[K, List[T]], List[Dict[..]], .... True for
 * a scalar/str/float directly, a tuple shape every position of which
 * tuple_position_eq_ok admits, or a List/Dict whose own element recurses into
 * this same rule. False for anything else (a struct, a protocol/sum, a Set —
 * a Set's own element is always scalar/str, so it never reaches this
 * predicate at all). The emitter's emit_native_nested_container_eq mints
 * exactly the helpers this predicate promises exist, the same
 * gate-admits-only-what-the-emitter-mints contract tuple_shape_eq_ok already
 * keeps for tuples. */
bool container_value_eq_ok(const struct velo_lang_type *t);

bool tup_cname_buf(const cg_t *cg, const struct velo_lang_type *tt, char *buf,
                   size_t cap);
bool eu_cname_buf(const cg_t *cg, const struct velo_lang_type *ut, char *buf,
                  size_t cap);
/* eu_cname_buf plus a `Socket` ok half — for the MOVING result edges only
 * (sync-call-to-async result, spawn `await` result). */
bool eu_cname_buf_in_task(const cg_t *cg, const struct velo_lang_type *ut,
                          char *buf, size_t cap);
bool eu_cname_buf_sync_moved(const cg_t *cg, const struct velo_lang_type *ut,
                             char *buf, size_t cap);
bool eu_cname_buf_moved(const cg_t *cg, const struct velo_lang_type *ut,
                        char *buf, size_t cap);
cg_ctype_t eu_ok_ctype(const struct velo_lang_type *ut);
const struct velo_lang_type *eu_ok_type(const struct velo_lang_type *ut);
/* The child's own result type an `await h ! TaskFault` (@p aw) widens: its
 * future operand's element, resolved (NULL when the operand is no future). */
const struct velo_lang_type *fault_view_child_type(const velo_ast_node_t *aw);
/* True when the `! TaskFault` view @p aw (an `await`, or a select `case`)
 * widens a `None` child: @p vt, the view's widened union, is `None ! E` and
 * the child is not itself a union. Such a view has no ok VALUE
 * to read or cross. THE READERS, which must agree: native_select_ok (the
 * select-capture crossing is skipped), fault_view_await_ok (the await's
 * result crossing is skipped) and emit_await_fault_view_read (the ok value is
 * not read). */
bool fault_view_ok_is_unit(const velo_ast_node_t *aw,
                           const struct velo_lang_type *vt);
/* The type a select `case` arm @p arm binds, resolved: a fault view's widened
 * union (its TYPE node's stamp), else the awaited future's element (a
 * `case v = recv(ch)` arm: the channel's element, the arm's stamp); NULL when
 * the operand is no typed future. Every reader of a capture's type asks
 * this: the frame's member identity (codegen_types_frame.c, twice),
 * select_capture_ctype, the gate (native_select_ok) and the view typedef
 * scan (codegen_program.c eu_view_typedef_visit). */
const struct velo_lang_type *select_case_bound_type(const velo_ast_node_t *arm);
/* is @p ut an error union whose ok half is None (`None ! E`)?
 * Such a union has no ok VALUE; it lowers as the ordinary by-value record
 * with a UNIT ok member (`uint8_t velo__ok`, always 0 -- never read as a
 * value). Its doxygen (codegen_eq.c) is the reader census. */
bool eu_ok_is_none(const struct velo_lang_type *ut);
bool binary_is_same_sum_ident_eq(const velo_ast_node_t *n);
const velo_ast_node_t *binary_sum_eq_decl(const velo_ast_node_t *n);

/* Where a mangled type goes: the FILE (unbounded) or a caller's buffer
 * (truncating at its cap).
 *
 * A sink, because the answer is RECURSIVE and cannot be handed back
 * as a borrowed text+len slice — see mangle_ctype_walk. The two consumers still
 * cannot share a MECHANISM (one streams a struct name of any length, the other
 * has a fixed cap), and routing the streaming half through the buffered one to
 * share the code would silently ADD truncation to a path that has none. So the
 * mechanism differs and the DECISION does not, which is what this is for. */
typedef struct {
    FILE *out;  /* streaming sink, or NULL */
    char *buf;  /* buffered sink, or NULL */
    size_t cap; /* bytes in buf, NUL included */
    size_t off; /* bytes written to buf so far */
    bool cut;   /* the buffered sink dropped bytes */
} cg_mangle_sink_t;

/* Defined in codegen_types.c. */
void mangle_ctype_walk(cg_mangle_sink_t *s, const cg_t *cg,
                       const struct velo_lang_type *t);

/* Call @p fn for EVERY statement that binds @p name, in body order. Returns
 * true as soon as @p fn does (which stops the walk).
 *
 * There is ONE traversal of the binding structure, and this is it: both "the
 * first binding" (scan_block_for_binding, which types the single C variable a
 * name gets) and "is the name bound again at another C type" (the gate) are
 * expressed as visitors over it. They were briefly two walks, and the second
 * silently omitted elif chains, try/except/finally, the `with … as` block, a
 * plain `name = value` binding and a comprehension's hoisted variable — so the
 * gate passed programs the emitter could not compile, which is the very hole it
 * exists to close. Adding a statement kind here fixes both at once.
 */
typedef bool (*binding_visit_fn)(const velo_ast_node_t *binding, void *ctx);

/* Defined in codegen_types_ctype.c. */
bool visit_block_bindings(const velo_ast_node_t *block, const char *name,
                          uint32_t len, binding_visit_fn fn, void *ctx,
                          bool captures);
const velo_ast_node_t *find_pattern_capture(const velo_ast_node_t *pat,
                                            const char *name, uint32_t len);
cg_ctype_t binding_ctype_named(const cg_t *cg, const velo_ast_node_t *b,
                               const char *name, uint32_t len,
                               const velo_ast_node_t **sdecl_out,
                               const struct velo_lang_type **type_out);

#endif /* VELO_LANG_CODEGEN_TYPES_INTERNAL_H */
