/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_render.inc -- struct dunders run in a sub-VM, the derived dunders
 * through cgstruct.h, and the render callbacks.
 *
 * A one-TU fragment of vm.c, included once at file scope so the dispatch loop
 * keeps inlining across it; it uses vm.c's types and earlier statics.
 */
#ifndef VELO_VM_C_FRAGMENT
#error "include only from vm.c"
#endif

/* Run a struct's 1-or-2-arg dunder (`__hash__(self)` / `__eq__(self, other)`)
 * synchronously in a fresh sub-VM — the eq/hash counterpart of
 * vm_render_struct. Injects `self` (and `other` when non-NULL) as the method's
 * locals, runs to completion (a coop-loop YIELD loops; a real park is
 * unsupported here, a fresh sub-VM has no engine — the checker forbids both
 * in these dunders, so this is a defence-in-depth
 * guard), and copies the SCALAR result
 * out. Latches any missing method / fault / suspension into @p *err + @p
 * errmsg, and a fault inside the dunder body's own position into @p where
 * (non-NULL). Returns false on any failure. */
static bool
vm_call_dunder(const velo_lang_program_t *program,
               const struct velo_lang_struct *self,
               const struct velo_lang_struct *other, const char *name,
               size_t name_len, velo_lang_type_kind_t ret_kind,
               velo_lang_value_t *out, vm_keyed_ctx_t *c)
{
    velo_error_code_t *err = &c->err;
    char *errmsg = c->fault.msg;
    size_t errmsg_cap = sizeof c->fault.msg;
    if (self == NULL) {
        /* A None struct as self (a keyed hash or eq): the method-on-None
         * fault native raises, blamed on the statement that ran it. */
        *err = VELO_ERROR_LANG_RUNTIME;
        snprintf(errmsg, errmsg_cap, VELO_LANG_FAULT_METHOD_ON_NONE_FMT,
                 (int)name_len, name);
        c->fault.line = 0;
        return false;
    }
    if (program == NULL || velo_lang_struct_decl(self) == NULL) {
        *err = VELO_ERROR_LANG_RUNTIME;
        snprintf(errmsg, errmsg_cap, "a set element has no %.*s", (int)name_len,
                 name);
        return false;
    }
    const velo_lang_function_t *fn =
        vm_method_fn(program, velo_lang_struct_decl(self), name, name_len);
    if (fn == NULL) {
        *err = VELO_ERROR_LANG_RUNTIME;
        snprintf(errmsg, errmsg_cap, "a set element has no %.*s", (int)name_len,
                 name);
        return false;
    }
    if (fn_is_derived_dunder(fn) && vm_struct_carried(self) &&
        (other != NULL || name_len == 8)) {
        /* A derived `__hash__`, or a derived `__eq__` against a present
         * query: the shared routine. A None query, or a
         * layout the routine does not carry, takes the sub-VM below (the
         * former faults on its first field read, as always). */
        vm_render_ctx_t r = {
            .program = program, .err = VELO_SUCCESS, .depth = c->depth};
        if (name_len == 8) {
            *out = velo_lang_int(vm_derived_hash(&r, self));
        } else {
            *out = velo_lang_bool(vm_derived_eq(&r, self, other));
        }
        if (r.err != VELO_SUCCESS) {
            *err = r.err;
            c->fault = r.fault;
            return false;
        }
        return true;
    }
    if (fn->depth_guard && vm_dunder_depth_refused(c->depth)) {
        /* position-less: the statement that called it is blamed */
        *err = VELO_ERROR_LANG_RUNTIME;
        vm_fault_text(errmsg, errmsg_cap, VELO_LANG_FAULT_CALL_DEPTH);
        c->fault.line = 0;
        return false;
    }
    vm_state_t sub;
    if (vm_state_init(&sub, program, &fn->chunk) != VELO_SUCCESS) {
        *err = VELO_ERROR_OUT_OF_MEMORY;
        snprintf(errmsg, errmsg_cap, "out of memory running %.*s",
                 (int)name_len, name);
        return false;
    }
    sub.no_park = true; /* a dunder sub-VM may not suspend (Blocker-2 fence) */
    sub.depth_base = c->depth;
    /* A method chunk's baked ret_kind is ANY; override so the sub-VM classifies
     * the result by its real scalar kind (int/bool) — a scalar never borrows a
     * pool, so it survives vm_state_fini (unlike __str__'s pool string). */
    sub.entry_ret_kind = ret_kind;
    /* `self`: the struct pointer, one slot. `other`: at the dunder's OWN
     * parameter kind, stored through the codec (a hand-written `__eq__(self,
     * other: <protocol or sum>)` has a two-slot cell parameter; bound as a bare
     * pointer, the callee's LOAD_W read the pointer bits as the tag -- a silent
     * wrong answer in Release, the lane's "parameter 1 is stamped struct, its
     * row says protocol" in Debug). Pinned by
     * test_vm_eq_protocol_other_matched. */
    uint8_t *dls = frame_lstamps(&fn->chunk, sub.frames[0].locals);
    sub.frames[0].locals[0] = VM_PTR_SLOT(self);
    VM_STAMP_AT(dls, 0, VELO_LT_STRUCT);
    if (other != NULL) {
        size_t orow = velo_chunk_param_local(&fn->chunk, 1);
        velo_lang_type_kind_t okind =
            fn->chunk.nparam_types > 1
                ? velo_lang_slot_kind_of_type(fn->chunk.param_types[1])
                : VELO_LT_STRUCT;
        if (velo_lang_slot_is_cell(okind)) {
            velo_lang_cell_store_inline(
                &sub.frames[0].locals[orow],
                velo_lang_cell_of(
                    VELO_LT_STRUCT,
                    velo_lang_struct_value((struct velo_lang_struct *)other)));
        } else {
            sub.frames[0].locals[orow] = VM_PTR_SLOT(other);
        }
        VM_STAMP_AT(dls, orow,
                    velo_lang_slot_is_cell(okind) ? VELO_VM_KIND_CELL : okind);
        if (velo_lang_slot_is_cell(okind)) {
            VM_STAMP_AT(dls, orow + 1, VELO_VM_KIND_HI);
        }
    }
    (void)dls;
    uint32_t sleep_ms = 0;
    vm_outcome_t oc;
    while ((oc = vm_run_until_suspend(&sub, &sleep_ms)) == VM_OUTCOME_YIELD) {
        /* a coop loop inside the dunder resumes at its back-edge */
    }
    if (oc == VM_OUTCOME_DONE) {
        vm_nested_fault_chain(&sub, 0);
    }
    bool ok = true;
    if (oc != VM_OUTCOME_DONE) {
        *err = VELO_ERROR_LANG_UNSUPPORTED;
        snprintf(errmsg, errmsg_cap,
                 "a set element's %.*s may not suspend (sleep/await/spawn)",
                 (int)name_len, name);
        ok = false;
    } else if (sub.status != VELO_SUCCESS) {
        *err = sub.status;
        c->fault = sub.diag; /* message + the dunder's own position */
        ok = false;
    } else {
        /* the scalar result, widened by ret_kind at the sub-VM's done */
        *out = velo_lang_cell_payload(sub.result);
    }
    vm_state_fini(&sub);
    return ok;
}

/* The keyed-ops hash callback (vm_keyed_open): run the struct element's
 * `__hash__` (the slot is its pointer) in a sub-VM, yielding its table hash
 * (velo_cgkeyed_struct_hash).
 * false (with the fault latched in the ctx) if it faults/suspends -- or if an
 * earlier element in the same span already did, so a faulted span runs no
 * further dunder. */
static bool
vm_keyed_hash(void *vctx, int64_t slot, int64_t *out)
{
    vm_keyed_ctx_t *c = vctx;
    if (c->err != VELO_SUCCESS) {
        return false; /* an earlier element already faulted */
    }
    velo_lang_value_t r;
    if (!vm_call_dunder(c->program,
                        (const struct velo_lang_struct *)(uintptr_t)slot, NULL,
                        "__hash__", 8, VELO_LT_INT, &r, c)) {
        return false;
    }
    *out = velo_cgkeyed_struct_hash(r.as.i);
    return true;
}

/* The keyed-ops equality callback: run `stored.__eq__(query)` in a sub-VM,
 * yielding its bool. */
static bool
vm_keyed_eq(void *vctx, int64_t stored, int64_t query, bool *out)
{
    vm_keyed_ctx_t *c = vctx;
    if (c->err != VELO_SUCCESS) {
        return false;
    }
    velo_lang_value_t r;
    if (!vm_call_dunder(c->program,
                        (const struct velo_lang_struct *)(uintptr_t)stored,
                        (const struct velo_lang_struct *)(uintptr_t)query,
                        "__eq__", 6, VELO_LT_BOOL, &r, c)) {
        return false;
    }
    *out = r.as.b;
    return true;
}

/* ---- the @derive'd dunders through velo/lang/cgstruct.h --
 *
 * A struct's DERIVED `__eq__` / `__hash__` / `__str__` (typecheck_derive.c
 * marks the synthesized method `derived`) is not run as bytecode: the
 * three sites that reach a dunder -- CALL_METHOD (an explicit call, and the
 * checker's `==` rewrite), the keyed callbacks (vm_call_dunder, a struct set
 * or dict key) and the render ops (print / str) -- short-circuit
 * to the shared routine over the object's LAYOUT, the same routine the emitted
 * C calls (DEC-560-5 (a)). The synthesized chunk stays compiled and is what
 * still runs for the one shape the routine does not take, a derived
 * `__eq__` whose `other` is None (it faults on its first field read, as it
 * always did). What stays the VM's is the ops record below: a FIELD whose
 * own type has a hand-written dunder runs it in a sub-VM as before; a field
 * with a derived one recurses through the routine; an enum field renders by
 * its string form through the enum render path. */

/* cgstruct.h reads a cell's object word at +8 (native's velo_cgproto.velo__obj;
 * the emitted C asserts its own side beside every derived-ops table). */
VELO_STATIC_ASSERT_GLOBAL(offsetof(velo_lang_cell_t, as) == 8,
                          cgstruct_cell_object_word_is_the_second_word);

/* The cgstruct.h view of a VM layout: the same kinds/offsets vectors, plus
 * the struct's base name (`Box`, not a clone's mangling), and the VM layout
 * it views (a callback reads its field TYPES: an enum field's decl). The
 * view is the FIRST member, so the `const velo_cgstruct_layout *` a callback
 * receives is the vm_cg_view_t by a plain cast. */
typedef struct vm_cg_view {
    velo_cgstruct_layout cg;
    const velo_lang_struct_layout_t *vm;
} vm_cg_view_t;

static vm_cg_view_t
vm_cg_layout(const velo_lang_struct_layout_t *L)
{
    vm_cg_view_t v;
    uint32_t nlen = 6;
    v.cg.velo__name =
        L->decl != NULL ? velo_ast_decl_base_name(L->decl, &nlen) : "struct";
    v.cg.velo__name_len = nlen;
    v.cg.velo__nfields = L->nfields;
    v.cg.velo__kinds = L->kinds;
    v.cg.velo__offsets = L->offsets;
    v.vm = L;
    return v;
}

/* Whether @p fn is a struct's DERIVED `__eq__`/`__hash__`/`__str__` -- the
 * three the shared routines replace. An enum's minted name task is derived
 * too but is a plain task (method_of NULL), and a `@derive[iter]` method is
 * a method but not one of the three. */
static bool
fn_is_derived_dunder(const velo_lang_function_t *fn)
{
    if (fn->decl == NULL || !fn->decl->derived || fn->method_of == NULL ||
        fn->method_of->kind != VELO_AST_STRUCT_DECL) {
        return false;
    }
    return (fn->name_len == 6 && memcmp(fn->name, "__eq__", 6) == 0) ||
           (fn->name_len == 8 && memcmp(fn->name, "__hash__", 8) == 0) ||
           (fn->name_len == 7 && memcmp(fn->name, "__str__", 7) == 0);
}

/* The method @p name of struct @p decl in @p program's table, or NULL -- the
 * one copy of the (method_of, name) scan every dunder site makes. */
static const velo_lang_function_t *
vm_method_fn(const velo_lang_program_t *program, const velo_ast_node_t *decl,
             const char *name, size_t name_len)
{
    if (program == NULL || decl == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < program->count; i++) {
        const velo_lang_function_t *cand = &program->functions[i];
        if (cand->method_of == decl && cand->name_len == name_len &&
            memcmp(cand->name, name, name_len) == 0) {
            return cand;
        }
    }
    return NULL;
}

/* Whether @p s's derived dunders take the shared routine: its layout's every
 * field kind is one the routine carries (velo_cgstruct_layout_carried). A
 * generic instantiated at a container field (`Box[List[int]]` with
 * `@derive[eq]`) is not, and keeps running its synthesized chunk. */
static bool
vm_struct_carried(const struct velo_lang_struct *s)
{
    vm_cg_view_t v = vm_cg_layout(velo_lang_struct_layout_of(s));
    return velo_cgstruct_layout_carried(&v.cg);
}

static bool vm_sops_struct_eq(void *vctx, const velo_cgstruct_layout *l,
                              uint32_t i, const void *a, const void *b,
                              bool *out);
static bool vm_sops_field_str(void *vctx, const velo_cgstruct_layout *l,
                              uint32_t i, const void *obj,
                              velo_cgstruct_sb *sb);

/* The VM's ops record over a render ctx (program + fault latch); an enum
 * member is its 8-byte slot (the NULL default). */
static velo_cgstruct_ops
vm_sops(vm_render_ctx_t *rctx)
{
    velo_cgstruct_ops ops;
    ops.velo__ctx = rctx;
    ops.velo__struct_eq = vm_sops_struct_eq;
    ops.velo__enum_i64 = NULL;
    ops.velo__field_str = vm_sops_field_str;
    return ops;
}

static bool
vm_derived_eq(vm_render_ctx_t *rctx, const struct velo_lang_struct *a,
              const struct velo_lang_struct *b)
{
    vm_cg_view_t v = vm_cg_layout(velo_lang_struct_layout_of(a));
    velo_cgstruct_ops ops = vm_sops(rctx);
    return velo_cgstruct_derived_eq(&v.cg, a->slots, b->slots, &ops);
}

static int64_t
vm_derived_hash(vm_render_ctx_t *rctx, const struct velo_lang_struct *s)
{
    vm_cg_view_t v = vm_cg_layout(velo_lang_struct_layout_of(s));
    velo_cgstruct_ops ops = vm_sops(rctx);
    return velo_cgstruct_derived_hash(&v.cg, s->slots, &ops);
}

/* The derived `__str__` of @p s appended to @p sb; a field dunder's fault is
 * latched in @p rctx, an OOM is the buffer's. */
static void
vm_derived_str(vm_render_ctx_t *rctx, const struct velo_lang_struct *s,
               velo_cgstruct_sb *sb)
{
    vm_cg_view_t v = vm_cg_layout(velo_lang_struct_layout_of(s));
    velo_cgstruct_ops ops = vm_sops(rctx);
    (void)velo_cgstruct_derived_str(&v.cg, s->slots, &ops, sb);
}

/* Latch an OOM of a derived `__str__`'s buffer as the render's fault (the
 * wording vm_render_run uses for its own). */
static void
vm_derived_str_oom(vm_render_ctx_t *rctx)
{
    rctx->err = VELO_ERROR_OUT_OF_MEMORY;
    snprintf(rctx->fault.msg, sizeof(rctx->fault.msg),
             "out of memory rendering __str__");
}

/* The ops `struct_eq` callback: a struct field's own equality -- its
 * `__eq__` (derived: the routine again; hand-written: a sub-VM, as a keyed
 * container runs one), else identity. Both present. A sum field's cells:
 * two variants are unequal, one variant compares the same way. */
static bool
vm_sops_struct_eq(void *vctx, const velo_cgstruct_layout *l, uint32_t i,
                  const void *a, const void *b, bool *out)
{
    vm_render_ctx_t *rctx = vctx;
    const struct velo_lang_struct *x = a;
    const struct velo_lang_struct *y = b;
    if (l->velo__kinds[i] == VELO_LT_SUM) {
        /* a sum field: the cells' objects, which must be one variant (the
         * VM's cell tag is the value kind, not the variant) */
        x = velo_cgstruct__cell_obj(a, 0);
        y = velo_cgstruct__cell_obj(b, 0);
        if (velo_lang_struct_decl(x) != velo_lang_struct_decl(y)) {
            *out = false;
            return true;
        }
    }
    const velo_lang_function_t *fn =
        vm_method_fn(rctx->program, velo_lang_struct_decl(x), "__eq__", 6);
    if (fn == NULL) {
        *out = x == y;
        return true;
    }
    if (fn_is_derived_dunder(fn) && vm_struct_carried(x)) {
        *out = vm_derived_eq(rctx, x, y);
        return rctx->err == VELO_SUCCESS;
    }
    /* A hand-written `__eq__`, or a derived one the routine does not carry:
     * the sub-VM, as a keyed container runs one. */
    vm_keyed_ctx_t kc = {
        .program = rctx->program, .err = VELO_SUCCESS, .depth = rctx->depth};
    velo_lang_value_t r;
    if (!vm_call_dunder(rctx->program, x, y, "__eq__", 6, VELO_LT_BOOL, &r,
                        &kc)) {
        rctx->err = kc.err;
        rctx->fault = kc.fault;
        return false;
    }
    *out = r.as.b;
    return true;
}

/* The ops `field_str` callback: a struct or sum field's string form (the
 * struct's or held variant's `__str__` derived or hand-written, else the
 * opaque `#Name` print falls back to) or an enum field's (its string form,
 * else its integer) -- the same text
 * `str(self.f)` gave in the synthesized body, through THE walker's struct /
 * enum arm with the VM's render ops (one copy of both fallbacks). */
static bool
vm_sops_field_str(void *vctx, const velo_cgstruct_layout *l, uint32_t i,
                  const void *obj, velo_cgstruct_sb *sb)
{
    vm_render_ctx_t *rctx = vctx;
    const velo_lang_struct_layout_t *L = ((const vm_cg_view_t *)l)->vm;
    const int64_t *at =
        (const int64_t *)((const char *)obj + l->velo__offsets[i]);
    velo_lang_render_desc_t fd = {0};
    fd.velo__kind = l->velo__kinds[i];
    if (fd.velo__kind == VELO_LT_ENUM) {
        const velo_lang_type_t *ft = L->ftypes != NULL ? L->ftypes[i] : NULL;
        const velo_ast_node_t *edecl =
            ft != NULL && ft->kind == VELO_LT_ENUM ? ft->sdecl : NULL;
        fd.velo__ref = edecl;
        fd.velo__enum_form =
            edecl != NULL ? (uint8_t)velo_lang_enum_str_form(edecl) : 0;
    }
    /* The ops over the SAME ctx (never re-opened: an earlier field's fault
     * must stay latched). */
    velo_lang_render_ops_t rops = vm_render_ops(rctx);
    /* a sum field is an inline cell: the walker takes its address */
    velo_lang_render_slot(
        sb, &rops, &fd,
        fd.velo__kind == VELO_LT_SUM ? (int64_t)(uintptr_t)at : *at, false);
    return rctx->err == VELO_SUCCESS;
}

/* The CALL_METHOD short-circuit (vm_ops_call.inc): @p callee, a derived
 * dunder, on receiver @p self with @p other (`__eq__`'s argument, present;
 * NULL for the one-argument dunders), its result in @p *out (a `__str__`'s
 * string minted in @p pool). false = faulted / OOM, latched in @p rctx. */
static bool
vm_derived_method_call(vm_render_ctx_t *rctx, const velo_lang_function_t *fn,
                       const struct velo_lang_struct *self,
                       const struct velo_lang_struct *other,
                       velo_lang_string_pool_t *pool, velo_lang_value_t *out)
{
    if (fn->name_len == 8) {
        *out = velo_lang_int(vm_derived_hash(rctx, self));
    } else if (fn->name_len == 6) {
        *out = velo_lang_bool(vm_derived_eq(rctx, self, other));
    } else {
        velo_cgstruct_sb sb;
        velo_cgstruct_sb_init(&sb, velo_memory_budget_grow, NULL);
        vm_derived_str(rctx, self, &sb);
        struct velo_lang_string *s = NULL;
        if (rctx->err == VELO_SUCCESS) {
            s = sb.velo__oom
                    ? NULL
                    : velo_lang_string_new(pool, sb.velo__buf, sb.velo__len);
            if (s == NULL) {
                vm_derived_str_oom(rctx);
            }
        }
        velo_memory_budget_free(sb.velo__buf);
        *out = velo_lang_string_value(s);
    }
    return rctx->err == VELO_SUCCESS;
}

/* Run render function @p fn (a struct's `__str__` method or an enum's string
 * form) synchronously in a fresh sub-VM with @p self as local 0 and write its
 * returned string to @p out. A fault, OOM or suspension is latched in @p rctx
 * for the OP_PRINT site to raise; the caller has already decided @p fn is the
 * render function. @p self is a BARE value of the caller's static kind
 * @p self_kind (a struct's pointer, an enum's int): the render function's
 * first parameter is that type, so no tag is read. */
static void
vm_render_run(vm_render_ctx_t *rctx, const velo_lang_function_t *fn,
              velo_lang_type_kind_t self_kind, velo_lang_value_t self,
              velo_lang_render_sink_t *out)
{
    if (fn->depth_guard && vm_dunder_depth_refused(rctx->depth)) {
        /* position-less: the statement that rendered it is blamed */
        rctx->err = VELO_ERROR_LANG_RUNTIME;
        vm_fault_text(rctx->fault.msg, sizeof(rctx->fault.msg),
                      VELO_LANG_FAULT_CALL_DEPTH);
        rctx->fault.line = 0;
        return;
    }
    vm_state_t sub;
    if (vm_state_init(&sub, rctx->program, &fn->chunk) != VELO_SUCCESS) {
        rctx->err = VELO_ERROR_OUT_OF_MEMORY;
        snprintf(rctx->fault.msg, sizeof(rctx->fault.msg),
                 "out of memory rendering __str__");
        return;
    }
    sub.no_park = true; /* a dunder sub-VM may not suspend (Blocker-2 fence) */
    sub.depth_base = rctx->depth;
    /* `__str__` always returns str (the checker validates its signature), but a
     * method chunk's baked ret_kind is ANY — override it so the sub-VM's
     * completion classifies the result by its STATIC string kind (so
     * escaping_ref_name/result_borrows_pool see LT_STRING, not an ANY that
     * would misclassify a pool-borrowing string result). */
    sub.entry_ret_kind = VELO_LT_STRING;
    /* Inject `self` as local 0 (the method's first parameter) at the
     * parameter's own kind -- a struct's pointer, or an enum's int for an
     * enum's string form (vm_render_enum); the struct borrows the outer VM's
     * pools, which stay alive across this render. The parameter's recorded
     * kind IS @p self_kind (asserted); the old fallback that read it off a
     * tagged cell for a parameter-less chunk was measured dead (no corpus
     * program and no test reaches it). */
    assert(!velo_lang_slot_is_cell(self_kind));
    assert(fn->chunk.nparam_types == 0 ||
           velo_lang_slot_kind_of_type(fn->chunk.param_types[0]) == self_kind);
    sub.frames[0].locals[0] = velo_lang_slot_of(self_kind, self);
    VM_STAMP_AT(frame_lstamps(&fn->chunk, sub.frames[0].locals), 0, self_kind);
    uint32_t sleep_ms = 0;
    /* A coop loop's YIELD is engineless-resumable (see velo_lang_vm_exec): loop
     * on it, while any REAL park (sleep/await/spawn) still classifies as
     * unsupported below. Both are a GUARD only: the checker rejects a
     * waiting `__str__` (coop loops included); this keeps
     * a hand-built chunk from hanging. */
    vm_outcome_t oc;
    while ((oc = vm_run_until_suspend(&sub, &sleep_ms)) == VM_OUTCOME_YIELD) {
        /* resume at the saved back-edge */
    }
    if (oc == VM_OUTCOME_DONE) {
        vm_nested_fault_chain(&sub, 0);
    }
    if (oc != VM_OUTCOME_DONE) {
        /* A fresh sub-VM has no engine, so any suspension is unsupported here
         * and reported as LANG_UNSUPPORTED. */
        rctx->err = VELO_ERROR_LANG_UNSUPPORTED;
        snprintf(rctx->fault.msg, sizeof(rctx->fault.msg),
                 "__str__ may not suspend (sleep/await/spawn)");
    } else if (sub.status != VELO_SUCCESS) {
        rctx->err = sub.status;
        rctx->fault = sub.diag; /* message + the dunder's own position */
    } else if (sub.result.as.str != NULL) {
        /* __str__ is checker-typed to return str; a NULL payload (None) writes
         * nothing. No value-tag read. */
        velo_lang_sink_write(out, velo_lang_str_bytes(sub.result.as.str),
                             velo_lang_str_len(sub.result.as.str));
    }
    vm_state_fini(&sub);
}

/* The ops `str_struct` callback (VM): stringify a struct via its `__str__`
 * method for THE walker (print, str(), a derived `__str__`'s field). Runs
 * the method synchronously in a fresh sub-VM with `self` as its only
 * argument, then writes the returned string's bytes to @p out (copied out
 * before the sub-VM's pools are freed). Returns true if the struct defines
 * `__str__` (rendered, or a fault recorded in the ctx for the site to
 * raise); false if it has none, so the walker writes the opaque `#<Name>`
 * form. @p d is unread: the VM finds the method by the OBJECT's decl (a
 * protocol/sum slot's descriptor names the protocol).
 * `__str__` must not suspend — the checker rejects one that could;
 * behind it, a fresh sub-VM has no engine, so a sleep/await reaching
 * here (a hand-built chunk) is a clean runtime error, not a hang. */
static bool
vm_render_struct(void *vctx, velo_lang_render_sink_t *out,
                 const velo_lang_render_desc_t *d, const void *obj)
{
    vm_render_ctx_t *rctx = vctx;
    const struct velo_lang_struct *s = obj;
    (void)d;
    if (rctx->err != VELO_SUCCESS) {
        return true; /* an earlier __str__ faulted; render nothing more */
    }
    const velo_lang_function_t *fn =
        vm_method_fn(rctx->program, velo_lang_struct_decl(s), "__str__", 7);
    if (fn == NULL) {
        return false; /* no __str__ -> opaque `#<Name>` form */
    }
    if (fn_is_derived_dunder(fn) && vm_struct_carried(s)) {
        /* A derived `__str__`: the shared routine, its text
         * written through; a field dunder's fault is latched as below. */
        velo_cgstruct_sb sb;
        velo_cgstruct_sb_init(&sb, velo_memory_budget_grow, NULL);
        vm_derived_str(rctx, s, &sb);
        if (rctx->err == VELO_SUCCESS && sb.velo__oom) {
            vm_derived_str_oom(rctx);
        }
        if (rctx->err == VELO_SUCCESS) {
            velo_lang_sink_write(out, sb.velo__buf, sb.velo__len);
        }
        velo_memory_budget_free(sb.velo__buf);
        return true;
    }
    vm_render_run(rctx, fn, VELO_LT_STRUCT,
                  velo_lang_struct_value((struct velo_lang_struct *)s), out);
    return true;
}

/* The ops `str_enum` callback (VM): stringify enum value @p v of
 * the enum @p d describes (its decl in @c velo__ref, its string form in
 * @c velo__enum_form, never NONE here) -- an enum nested in a printed
 * container, or a derived `__str__`'s enum field -- by running its string
 * form: the hand-written `__str__` method, or the minted `@derive[name]`
 * task (found by the one spelling velo_mangle_derived_task). Same sub-VM
 * discipline and fault latching as a struct's `__str__` (vm_render_run).
 * Returns false when no function is found (the walker then prints the
 * integer). */
static bool
vm_render_enum(void *vctx, velo_lang_render_sink_t *out,
               const velo_lang_render_desc_t *d, int64_t v)
{
    vm_render_ctx_t *rctx = vctx;
    const velo_ast_node_t *edecl = d->velo__ref;
    velo_enum_str_form_t form = (velo_enum_str_form_t)d->velo__enum_form;
    if (rctx->err != VELO_SUCCESS) {
        return true; /* an earlier __str__ faulted; render nothing more */
    }
    if (rctx->program == NULL || edecl == NULL) {
        return false;
    }
    char minted[VELO_LANG_EVAL_ERROR_MAX];
    size_t minted_len = 0;
    if (form == VELO_ENUM_STR_NAME_TASK) {
        int n =
            velo_mangle_derived_task(minted, sizeof minted, edecl->text,
                                     edecl->text_len, edecl->mod_id, "name");
        if (n < 0 || (size_t)n >= sizeof minted) {
            return false;
        }
        minted_len = (size_t)n;
    }
    const velo_lang_function_t *fn = NULL;
    for (size_t i = 0; i < rctx->program->count; i++) {
        const velo_lang_function_t *cand = &rctx->program->functions[i];
        bool hit = form == VELO_ENUM_STR_METHOD
                       ? cand->method_of == edecl && cand->name_len == 7 &&
                             memcmp(cand->name, "__str__", 7) == 0
                       : cand->method_of == NULL &&
                             cand->name_len == minted_len &&
                             memcmp(cand->name, minted, minted_len) == 0;
        if (hit) {
            fn = cand;
            break;
        }
    }
    if (fn == NULL) {
        return false;
    }
    vm_render_run(rctx, fn, VELO_LT_ENUM, velo_lang_int(v), out);
    return true;
}

/* The ops `obj_name` callback (VM): the concrete declared name of struct
 * @p obj for the walker's opaque `#Name` form -- the object's own decl (a
 * protocol/sum slot's descriptor names the protocol, not the variant);
 * `struct` for a decl-less one. */
static const char *
vm_render_obj_name(void *vctx, const void *obj, uint32_t *len)
{
    (void)vctx;
    const velo_ast_node_t *decl =
        velo_lang_struct_decl((const struct velo_lang_struct *)obj);
    if (decl == NULL) {
        *len = 6;
        return "struct";
    }
    return velo_ast_struct_shown_name(decl, len);
}

/* The ops `faulted` callback (VM): an earlier `__str__` latched a fault, so
 * the walker writes nothing more. */
static bool
vm_render_faulted(const void *vctx)
{
    return ((const vm_render_ctx_t *)vctx)->err != VELO_SUCCESS;
}

/* Render `main`'s returned ERROR HALF into @p out (at most
 * @p out_cap bytes, NUL-terminated) through THE walker's main-error line
 * (velo_lang_render_main_error, render.h): "<TypeName>:
 * <__str__ text>" when the struct defines `__str__`, else -- or when that
 * `__str__` faults -- the opaque "#<TypeName>" form. The SAME call the C
 * backend's emitted `velo__render_main_error` makes (codegen_render_desc.c),
 * so the two lines are one copy; the `__str__` runs through the VM's render
 * ops (vm_render_struct: a sub-VM, or the derived routine).
 *
 * Runs while @p program's dispatch table and the pools the error struct
 * lives in are BOTH still alive; the caller (lang_vm_run_fn) does this
 * before vm_state_fini, mirroring the C backend's render before its arena
 * is freed. A fault while rendering degrades to the opaque form (the ops
 * ctx is local, so nothing propagates): reporting main's error must never
 * itself become a second, different failure to report. */
static void
lang_vm_render_main_error(const velo_lang_program_t *program,
                          struct velo_lang_struct *s, char *out, size_t out_cap)
{
    const velo_ast_node_t *decl = velo_lang_struct_decl(s);
    velo_lang_render_desc_t d;
    memset(&d, 0, sizeof d);
    d.velo__kind = VELO_LT_STRUCT;
    if (decl != NULL) {
        d.velo__name = velo_ast_struct_shown_name(decl, &d.velo__name_len);
        d.velo__ref = decl;
    }
    vm_render_ctx_t rctx;
    velo_lang_render_ops_t ops = vm_render_open(&rctx, program, 0);
    bool has_str = program != NULL && decl != NULL &&
                   vm_method_fn(program, decl, "__str__", 7) != NULL;
    velo_lang_render_sink_t sink;
    velo_lang_render_sink_init(&sink, velo_memory_budget_grow, NULL);
    /* An ambient error struct (no `__str__`): its first field is the text. */
    const velo_cgstr *text =
        (!has_str && velo_ast_is_ambient_error(decl))
            ? velo_lang_render__str(*velo_lang_struct_slot_at(s, 0))
            : NULL;
    velo_lang_render_main_error(&sink, &ops, &d, s, has_str, text);
    if (sink.velo__oom) {
        snprintf(out, out_cap, "#%.*s", (int)d.velo__name_len,
                 d.velo__name != NULL ? d.velo__name : "struct");
    } else {
        snprintf(out, out_cap, "%.*s", (int)sink.velo__len,
                 sink.velo__buf != NULL ? sink.velo__buf : "");
    }
    velo_memory_budget_free(sink.velo__buf);
}
