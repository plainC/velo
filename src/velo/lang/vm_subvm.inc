/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_subvm.inc -- the sub-VM boundary: the render and keyed ops records an
 * opcode opens around a dunder's sub-VM, its depth check, and how a nested
 * run's fault becomes the opcode's own.
 *
 * A one-TU fragment of vm.c, included once at file scope so the dispatch loop
 * keeps inlining across it; it uses vm.c's types and earlier statics.
 */
#ifndef VELO_VM_C_FRAGMENT
#error "include only from vm.c"
#endif

/* The EXPLICIT keyed-ops record for one opcode's span (DEC-412-3):
 * initialises @p c fresh and returns {vm_keyed_hash, vm_keyed_eq, c}, which the
 * arm passes to every set/dict call that may hash or compare a STRUCT element
 * (a scalar container ignores it -- dict.h's velo_lang_keyed_ops). Nothing is
 * installed anywhere, so there is nothing to restore on an early exit;
 * vm_keyed_drain reports the span's fault. */
static velo_cgkeyed_ops
vm_keyed_open(vm_keyed_ctx_t *c, const velo_lang_program_t *program,
              size_t depth)
{
    c->program = program;
    c->err = VELO_SUCCESS;
    c->depth = depth;
    c->fault.msg[0] = '\0';
    c->fault.line = 0;
    c->fault.col = 0;
    c->fault.path = NULL;
    return (velo_cgkeyed_ops){vm_keyed_hash, vm_keyed_eq, c};
}

/* The EXPLICIT render-ops record for one opcode's span (the
 * twin of vm_keyed_open): initialises @p c fresh and returns the VM's half
 * of THE walker (velo/lang/render.h) -- the value layer's container bodies
 * (native.c), a struct's `__str__` and an enum's string form (sub-VM calls
 * below), the concrete struct name of an opaque render, and the fault test
 * the walker asks before every further element. Nothing is installed
 * anywhere, so there is nothing to restore on an early exit; the site reads
 * @p c->err afterwards (vm_sub_fault_propagate).
 * vm_render_ops is the record over an ALREADY-open ctx (a nested render
 * inside a derived `__str__` keeps the span's latch). */
static velo_lang_render_ops_t
vm_render_ops(vm_render_ctx_t *c)
{
    velo_lang_render_ops_t ops;
    ops.velo__ctx = c;
    ops.velo__body_of = velo_lang_render_body_of;
    ops.velo__str_struct = vm_render_struct;
    ops.velo__str_enum = vm_render_enum;
    ops.velo__obj_name = vm_render_obj_name;
    ops.velo__faulted = vm_render_faulted;
    return ops;
}

static velo_lang_render_ops_t
vm_render_open(vm_render_ctx_t *c, const velo_lang_program_t *program,
               size_t depth)
{
    c->program = program;
    c->err = VELO_SUCCESS;
    c->depth = depth;
    c->fault.msg[0] = '\0';
    c->fault.line = 0;
    c->fault.col = 0;
    c->fault.path = NULL;
    return vm_render_ops(c);
}

/* May a GUARDED dunder (recursion_plan.h) start its sub-VM at call depth
 * @p depth? Not past the frame budget, nor below the C stack floor: every
 * nested sub-VM runs on the C stack. */
static bool
vm_dunder_depth_refused(size_t depth)
{
    return depth >= (size_t)VELO_VM_MAX_FRAMES || velo_stack_floor_reached();
}

/* THE sub-VM fault boundary: a fault raised in
 * a NESTED vm_state_t -- a generator pull, a keyed container's implicit
 * `__hash__`/`__eq__`, a `__str__` under print/str/f-string -- is reported
 * as the OUTER opcode's own. Copies @p inner's message into @p msg (@p cap
 * bytes) and, only when @p inner carries a real position (@c line != 0),
 * copies it into @p vm's diag and sets @p *latched so `done:` keeps it
 * rather than overwriting it with this frame's own statement. The rule it
 * encodes is docs/lang/README.md's position rule at a sub-VM boundary: the
 * INNER position wins when it has one ("innermost wins",
 * native's first-wins slot does the same); a position-less inner fault (a
 * suspension refusal, OOM, the generator depth cap -- nothing inside ran)
 * leaves the enclosing statement blamed. The one copy: every boundary
 * reports through it. */
static void
vm_sub_fault_propagate(vm_state_t *vm, const velo_lang_eval_diag_t *inner,
                       char *msg, size_t cap, bool *latched)
{
    snprintf(msg, cap, "%s", inner->msg);
    if (inner->line != 0) {
        vm->diag.line = inner->line;
        vm->diag.col = inner->col;
        vm->diag.path = inner->path;
        *latched = true;
    }
}

/* Report whether a `__hash__`/`__eq__` faulted inside a vm_keyed_open span
 * (true = clean). On a fault it latches the fault as the opcode's own --
 * `*rc`, @p msg and the dunder's own position (vm_sub_fault_propagate) -- so
 * a dispatch arm only has to `goto done`. */
static bool
vm_keyed_drain(const vm_keyed_ctx_t *c, vm_state_t *vm, bool *latched,
               velo_error_code_t *rc, char *msg, size_t cap)
{
    if (c->err == VELO_SUCCESS) {
        return true;
    }
    *rc = c->err;
    vm_sub_fault_propagate(vm, &c->fault, msg, cap, latched);
    return false;
}
