/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* vm_debug.inc -- the debugger's read accessors over a parked VM's
 * frames and locals.
 *
 * A one-TU fragment of vm.c, included once at file scope so the dispatch loop
 * keeps inlining across it; it uses vm.c's types and earlier statics.
 */
#ifndef VELO_VM_C_FRAGMENT
#error "include only from vm.c"
#endif

struct vm_state_s *
velo_lang_debug_vm_state_of(velo_task_header_t *hdr)
{
    if (hdr == NULL) {
        return NULL;
    }
    /* IDENTITY BY run_fn is the whole of the "is this debuggable" test
     * (docs/debugger-core.md §2.4). A C task, an emitted native task or a
     * shell task answers NULL rather than being misread, and the 64-byte
     * header — which has no spare bits — needs no new field. The two VM
     * run_fns are distinct task TYPES with distinct enclosing structs, so each
     * must be recovered through its own container-of; sharing one arm would
     * hand back a vm_state at the wrong offset. */
    if (hdr->run_fn == lang_vm_run_fn) {
        return &VELO_CONTAINER_OF(hdr, lang_vm_task_t, header.base)->vm;
    }
    if (hdr->run_fn == lang_vm_child_run) {
        return &VELO_CONTAINER_OF(hdr, lang_vm_child_t, header.base)->vm;
    }
    return NULL;
}

int
velo_lang_debug_vm_nframes(const struct vm_state_s *vm)
{
    return vm != NULL ? vm->nframes : 0;
}

/* THE ONE BOUNDS CHECK the locals accessors share (D0 slice 4). Resolves
 * (vm, frame, index) to a frame, or NULL for any of the four ways it can miss:
 * no VM, no such frame, no such slot, a chunk with no slot table at all. Every
 * accessor below is a one-liner over it, so the check cannot be spelled
 * differently — or forgotten — at eleven sites. */
static const vm_frame_t *
debug_frame_slot(const struct vm_state_s *vm, int frame, int index)
{
    if (vm == NULL || frame < 0 || frame >= vm->nframes || index < 0) {
        return NULL;
    }
    const vm_frame_t *f = &vm->frames[frame];
    if (f->chunk == NULL || (size_t)index >= f->chunk->nlocals ||
        f->locals == NULL) {
        return NULL;
    }
    return f;
}

/* The value in slot @p index of @p frame, or None for any miss — which is also
 * what an unwritten slot holds (frame_locals_alloc zeroes, and
 * VELO_LANG_NONE == 0), so the two are deliberately indistinguishable: a
 * debugger asks velo_lang_debug_frame_locals for the difference. */
static velo_lang_cell_t
debug_local_value(const struct vm_state_s *vm, int frame, int index)
{
    const vm_frame_t *f = debug_frame_slot(vm, frame, index);
    if (f == NULL) {
        return velo_lang_cell_none();
    }
    /* The row's slot(s) decoded by the row's STATIC kind -- the debugger
     * API's value view, a CELL (the
     * caller has no static kind of its own; a bare row is widened by its
     * kind, a cell row is its inline pair). A HI twin, or a kind no type
     * names (a generator handle), is None here. */
    velo_vm_kind_t k = f->chunk->locals[index].slot_kind;
    if (k >= VELO_LT_KIND_COUNT) {
        return velo_lang_cell_none();
    }
    return velo_lang_cell_load_as(&f->locals[index], (velo_lang_type_kind_t)k);
}

int
velo_lang_debug_frame_locals(const struct vm_state_s *vm, int frame)
{
    /* The `locals == NULL` term (an arena OOM) keeps this in step with
     * debug_frame_slot, which refuses such a frame: reporting N slots that
     * every per-slot accessor then answers NULL for would break exactly the
     * disambiguation velo_lang_debug_local_defined tells a caller to make. */
    if (vm == NULL || frame < 0 || frame >= vm->nframes ||
        vm->frames[frame].chunk == NULL || vm->frames[frame].locals == NULL) {
        return 0;
    }
    return (int)vm->frames[frame].chunk->nlocals;
}

/* The latest pc before frame @p f's own pc that BINDS row @p index (a STORE /
 * STORE_W of it), else 0 for a parameter or capture row with no STORE before
 * the pc (bound by the caller before the body), else -1 (no binding site
 * before the pc). The STORE scan comes first: a body binding may reuse a
 * parameter's row (a match capture at the parameter's class), and that store
 * is what makes the row the user's name again. A site a breakpoint or step
 * patched reads through velo_lang_debug_displaced. A pc-linear answer, the
 * same approximation velo_lang_debug_local_defined makes: the debugger's
 * "which row is the user's `x`" rule. */
static long
debug_row_site(const vm_frame_t *f, int index)
{
    size_t end = f->pc < f->chunk->count ? f->pc : f->chunk->count;
    for (size_t p = end; p > 0; p--) {
        const velo_instr_t *in = &f->chunk->code[p - 1];
        if (in->op == VELO_OP_BREAK) {
            const velo_instr_t *orig = velo_lang_debug_displaced(in->arg);
            if (orig == NULL) {
                continue;
            }
            in = orig;
        }
        if ((in->op == VELO_OP_STORE || in->op == VELO_OP_STORE_W) &&
            in->arg == index) {
            return (long)p;
        }
    }
    return f->chunk->locals[index].first_defined_at == 0 ? 0 : -1;
}

/* The length of the SOURCE spelling of the local name @p name / @p len: the
 * slice up to a hygiene-rename joint, if it carries one. The
 * parser renames a comprehension's binder to `x___C___<n>` and a macro
 * expansion renames its binders to `x___X___<id>` (mangle.h); both put the
 * joint and its digits at the END, on a joint no source identifier can spell,
 * so cutting the slice there is what the checker's diagnostics do (they scrub
 * the joint and its digits, scrub_macro_joint) and leaves the name the
 * programmer wrote. A name with no joint is returned whole. */
static uint32_t
debug_name_source_len(const char *name, uint32_t len)
{
    static const char *const joints[] = {VELO_MANGLE_JOINT_COMPREHENSION,
                                         VELO_MANGLE_JOINT_EXPANSION};
    static const size_t joint_lens[] = {VELO_MANGLE_JOINT_COMPREHENSION_LEN,
                                        VELO_MANGLE_JOINT_EXPANSION_LEN};
    uint32_t cut = len;
    for (size_t j = 0; j < sizeof joints / sizeof joints[0]; j++) {
        for (uint32_t i = 0; i + joint_lens[j] <= cut; i++) {
            if (memcmp(name + i, joints[j], joint_lens[j]) == 0) {
                cut = i;
                break;
            }
        }
    }
    return cut;
}

/* Does @p name / @p len end in a tail loop's local-copy suffix
 * (mangle.h's VELO_MANGLE_TAIL_LOCAL)? */
static bool
debug_is_tail_local(const char *name, uint32_t len)
{
    return len > VELO_MANGLE_TAIL_LOCAL_LEN &&
           memcmp(name + len - VELO_MANGLE_TAIL_LOCAL_LEN,
                  VELO_MANGLE_TAIL_LOCAL, VELO_MANGLE_TAIL_LOCAL_LEN) == 0;
}

/* Does @p name / @p len hold the internal joint anywhere (a name the
 * compiler minted, mangle.h's VELO_MANGLE_JOINT_INTERNAL)? */
static bool
debug_is_minted(const char *name, uint32_t len)
{
    for (uint32_t i = 0; i + VELO_MANGLE_JOINT_INTERNAL_LEN <= len; i++) {
        if (memcmp(name + i, VELO_MANGLE_JOINT_INTERNAL,
                   VELO_MANGLE_JOINT_INTERNAL_LEN) == 0) {
            return true;
        }
    }
    return false;
}

/* Does frame @p f hold the tail loop's local copy of parameter row @p row
 * (`acc___I___cur` beside `acc`)? */
static bool
debug_has_tail_local(const vm_frame_t *f, const velo_local_entry_t *row)
{
    for (size_t j = 0; j < f->chunk->nlocals; j++) {
        const velo_local_entry_t *other = &f->chunk->locals[j];
        if (other->len == row->len + VELO_MANGLE_TAIL_LOCAL_LEN &&
            debug_is_tail_local(other->name, other->len) &&
            memcmp(other->name, row->name, row->len) == 0) {
            return true;
        }
    }
    return false;
}

const char *
velo_lang_debug_local_name(const struct vm_state_s *vm, int frame, int index,
                           uint32_t *out_len)
{
    if (out_len != NULL) {
        *out_len = 0;
    }
    const vm_frame_t *f = debug_frame_slot(vm, frame, index);
    if (f == NULL) {
        return NULL;
    }
    const velo_local_entry_t *row = &f->chunk->locals[index];
    /* A COMPILER TEMPORARY IS NOT A VARIABLE. It is recorded with an empty
     * name (velo_local_entry_t), and handing back a zero-length slice would
     * make a debugger print an empty row where a user expects nothing at all.
     * A cell row's HI twin is nameless too. */
    if (row->len == 0) {
        return NULL;
    }
    /* A SHADOWED ROW IS NOT A VARIABLE EITHER:
     * a name rebound at another kind got a fresh row, so `s` may own two;
     * listing both would show two `s`. The one answering the name is the
     * row whose latest binding SITE before the frame's pc is the latest
     * (debug_row_site) -- not the row created last, since a retype BACK to
     * an earlier kind writes the earlier row again (`v = 4`,
     * `v = "s"`, `v = 3` stores row 0, row 1, row 0). Ties (no site yet on
     * either) go to the higher index. The other row keeps its value and its
     * index, it just answers no name here. */
    long site = -2; /* computed once a same-name row turns up */
    for (int j = 0; (size_t)j < f->chunk->nlocals; j++) {
        const velo_local_entry_t *other = &f->chunk->locals[j];
        if (j == index || other->len != row->len ||
            memcmp(other->name, row->name, row->len) != 0) {
            continue;
        }
        if (site == -2) {
            site = debug_row_site(f, index);
        }
        long other_site = debug_row_site(f, j);
        if (other_site > site || (other_site == site && j > index)) {
            return NULL;
        }
    }
    /* A TAIL LOOP'S COPY IS THE PARAMETER: `acc___I___cur` holds the value
     * `acc` has in the source, so it answers to `acc` and the parameter row
     * it was copied from (stale after the first round) answers nothing.
     * Any other compiler-made name (a rewrite's temp, its prefix slot) is
     * no variable of the source. */
    if (debug_is_tail_local(row->name, row->len)) {
        uint32_t param = row->len - (uint32_t)VELO_MANGLE_TAIL_LOCAL_LEN;
        if (debug_is_minted(row->name, param)) {
            return NULL; /* a copy of a parameter a rewrite minted */
        }
        if (out_len != NULL) {
            *out_len = param;
        }
        return row->name;
    }
    if (debug_has_tail_local(f, row)) {
        return NULL;
    }
    if (debug_is_minted(row->name, row->len)) {
        return NULL;
    }
    uint32_t shown = debug_name_source_len(row->name, row->len);
    if (shown < row->len) {
        /* A scrubbed binder whose source name is ALSO a real local of this
         * frame (`k___C___1` beside `k`) is hidden: showing both under `k`
         * would make a lookup by name answer the dead binder. */
        for (int j = 0; (size_t)j < f->chunk->nlocals; j++) {
            const velo_local_entry_t *other = &f->chunk->locals[j];
            if (j != index && other->len == shown &&
                memcmp(other->name, row->name, shown) == 0) {
                return NULL;
            }
        }
    }
    if (out_len != NULL) {
        *out_len = shown;
    }
    return row->name;
}

/* Whether slot @p index of frame @p f has been WRITTEN: a parameter or capture
 * (row 0, written by the caller) or a slot a STORE has set the frame's written
 * bit for (DEC-72-R4 (a), frame_written_word). */
static bool
debug_slot_written(const vm_frame_t *f, int index)
{
    if (f->chunk->locals[index].first_defined_at == 0) {
        return true;
    }
    return (*frame_written_word(f->locals, (size_t)index) >>
            ((size_t)index % 64)) &
           1U;
}

bool
velo_lang_debug_local_defined(const struct vm_state_s *vm, int frame, int index)
{
    const vm_frame_t *f = debug_frame_slot(vm, frame, index);
    if (f == NULL) {
        return false;
    }
    /* `pc` is where this frame RESUMES: the stopping instruction for the
     * innermost frame (the BREAK arm writes it back before returning PAUSE),
     * and the instruction after the CALL for every outer one. Both are the
     * position the frame is logically AT, which is what the row's pc must be
     * compared against — so a caller's `x = f()` is correctly still unbound
     * while the debugger is stopped inside `f` (measured: without the strict
     * comparison below it reads as bound, because the CALL's resume point IS
     * the `STORE` the row names).
     *
     * A ROW OF 0 IS A PARAMETER (or a lambda capture): bound by the CALLER
     * before the body's first instruction, so it is in scope everywhere. No
     * body binding can land at 0 — every binding form emits its value before
     * defining the slot, so its row is at least 1 — which is what makes this
     * a category rather than a special case. */
    uint32_t at = f->chunk->locals[index].first_defined_at;
    /* THE THIRD TERM IS THE LOOP BACK EDGE, and without it this answers FALSE
     * for a local that demonstrably holds a value. A variable first bound
     * INSIDE a loop body has a row above the body's top, so on iteration 2 the
     * frame's pc is BELOW its row and a pc-only test un-defines it — measured
     * over three iterations: `defined 0` while the slot read 10 and then 20.
     * The term asks the frame's WRITTEN bitmap (DEC-72-R4 (a)):
     * only a `STORE` sets a body slot's bit, so it adds no false
     * positive, and it is what makes the answer about the SLOT rather than
     * about the control flow that reached it. (Asking "the slot is
     * not None" cannot work: an 8-byte slot cannot say it, and it would miss a
     * slot written WITH None.) */
    return at == 0 || (size_t)at < f->pc || debug_slot_written(f, index);
}

const velo_lang_type_t *
velo_lang_debug_local_type(const struct vm_state_s *vm, int frame, int index)
{
    const vm_frame_t *f = debug_frame_slot(vm, frame, index);
    if (f == NULL) {
        return NULL;
    }
    /* A row reused at another static type (`v = Circle(1)`, `v = "s"`,
     * `v = Sq(2)` share the struct row) is labelled by the binding site of
     * its LATEST store before the pc, not by its first binding:
     * the latest compiler-recorded bind type at or before that store
     * (velo_chunk_t::bind_types), else the row's own type. */
    const velo_chunk_t *ch = f->chunk;
    const velo_lang_type_t *type = ch->locals[index].type;
    if (ch->nbind_types > 0) {
        long site = debug_row_site(f, index);
        if (site > 0) {
            for (size_t i = ch->nbind_types; i > 0; i--) {
                const struct velo_bind_type *bt = &ch->bind_types[i - 1];
                if (bt->row == (uint32_t)index && (long)bt->pc <= site - 1) {
                    type = bt->type;
                    break;
                }
            }
        }
    }
    return type;
}

velo_lang_value_kind_t
velo_lang_debug_local_kind(const struct vm_state_s *vm, int frame, int index)
{
    const vm_frame_t *f = debug_frame_slot(vm, frame, index);
    if (f == NULL || !debug_slot_written(f, index)) {
        return VELO_LANG_NONE; /* no such slot, or not written yet */
    }
    /* BY THE SLOT's STATIC KIND, the tag every value of a
     * bare kind carries (velo_lang_slot_bare_tag) -- the type's SLOT kind,
     * so an `@extern` handle (statically a STRUCT) answers EXTERN, never a
     * velo struct. A STRUCT or handle slot may hold None (a
     * nullable struct, a NULL foreign pointer): its payload, not a tag,
     * says which. */
    velo_lang_cell_t v = debug_local_value(vm, frame, index);
    const velo_lang_type_t *t = f->chunk->locals[index].type;
    velo_lang_value_kind_t kind;
    if (t != NULL &&
        velo_lang_slot_bare_tag(velo_lang_slot_kind_of_type(t), &kind)) {
        return (kind == VELO_LANG_STRUCT || kind == VELO_LANG_EXTERN) &&
                       v.as.obj == NULL
                   ? VELO_LANG_NONE
                   : kind;
    }
    /* A CELL kind (sum, protocol, error union, ANY) carries its tag as data,
     * and a slot the checker records no type on (a comprehension binder, a
     * `select` capture, a compiler temporary) has only its value to ask. A
     * name rebound at another kind is a NEW row with its own type
     * (DEC-72-S4-8), so no row's type ever misreads its value. */
    return VELO_LANG_CELL_TAG_READ(v);
}

int64_t
velo_lang_debug_local_int(const struct vm_state_s *vm, int frame, int index)
{
    velo_lang_cell_t v = debug_local_value(vm, frame, index);
    return velo_lang_debug_local_kind(vm, frame, index) == VELO_LANG_INT
               ? v.as.i
               : 0;
}

double
velo_lang_debug_local_float(const struct vm_state_s *vm, int frame, int index)
{
    velo_lang_cell_t v = debug_local_value(vm, frame, index);
    return velo_lang_debug_local_kind(vm, frame, index) == VELO_LANG_FLOAT
               ? v.as.f
               : 0.0;
}

bool
velo_lang_debug_local_bool(const struct vm_state_s *vm, int frame, int index)
{
    velo_lang_cell_t v = debug_local_value(vm, frame, index);
    return velo_lang_debug_local_kind(vm, frame, index) == VELO_LANG_BOOL &&
           v.as.b;
}

size_t
velo_lang_debug_local_str(const struct vm_state_s *vm, int frame, int index,
                          char *buf, size_t bufsz)
{
    if (buf != NULL && bufsz > 0) {
        buf[0] = '\0';
    }
    velo_lang_cell_t v = debug_local_value(vm, frame, index);
    if (velo_lang_debug_local_kind(vm, frame, index) != VELO_LANG_STRING ||
        v.as.str == NULL) {
        return 0;
    }
    size_t len = velo_lang_str_len(v.as.str);
    if (buf != NULL && bufsz > 0) {
        size_t n = len < bufsz - 1 ? len : bufsz - 1;
        memcpy(buf, velo_lang_str_bytes(v.as.str), n);
        buf[n] = '\0';
    }
    return len;
}

bool
velo_lang_debug_local_array_stats(const struct vm_state_s *vm, int frame,
                                  int index, velo_lang_array_stats_t *out)
{
    velo_lang_cell_t v = debug_local_value(vm, frame, index);
    /* NULL ON EVERY REFUSAL, and the neutral description falls out of it: the
     * walk is TOTAL over a NULL array (array.h), so the three false arms —
     * no such slot, an unreached binding, a local of another kind — all reach
     * `out` through the same call and cannot answer three different flavours
     * of nothing. velo_lang_debug_local_kind answers NONE for the first two,
     * and NONE is not VELO_LANG_ARRAY. */
    const struct velo_lang_array *a =
        velo_lang_debug_local_kind(vm, frame, index) == VELO_LANG_ARRAY
            ? v.as.array
            : NULL;
    velo_lang_array_stats(a, out);
    return a != NULL;
}

/* THE ONE FRAME LOOKUP the two accessors below share (D2 slice 3). Unlike
 * debug_frame_slot it bounds no SLOT: a frame has a name and a position whether
 * or not it owns a local, and a program whose outer frame is a bare
 * `return f(x)` is exactly that case (the shapes fixture's `main`). */
static const vm_frame_t *
debug_frame_at(const struct vm_state_s *vm, int frame)
{
    if (vm == NULL || frame < 0 || frame >= vm->nframes) {
        return NULL;
    }
    return &vm->frames[frame];
}

const char *
velo_lang_debug_frame_name(const struct vm_state_s *vm, int frame,
                           uint32_t *out_len)
{
    if (out_len != NULL) {
        *out_len = 0;
    }
    const vm_frame_t *f = debug_frame_at(vm, frame);
    if (f == NULL || f->chunk == NULL || vm->program == NULL) {
        return NULL;
    }
    /* BY CHUNK IDENTITY, which is total rather than lucky: every frame's chunk
     * is `&program->functions[i].chunk` — the entry frame's included — because
     * a chunk is embedded BY VALUE in its function and all three CALL arms push
     * the address of one. A linear scan over a table of tens of functions,
     * consulted only while a human is reading a backtrace. */
    for (size_t i = 0; i < vm->program->count; i++) {
        const velo_lang_function_t *fn = &vm->program->functions[i];
        if (&fn->chunk != f->chunk) {
            continue;
        }
        if (fn->name == NULL || fn->name_len == 0) {
            return NULL;
        }
        if (fn->decl != NULL && fn->decl->body_of != NULL) {
            /* A worker a rewrite moved a body into shows as the task the
             * source wrote. */
            const velo_ast_node_t *src = velo_ast_source_task(fn->decl);
            const char *sn = src->src_name != NULL ? src->src_name : src->text;
            if (out_len != NULL) {
                *out_len =
                    src->src_name != NULL ? src->src_name_len : src->text_len;
            }
            return sn;
        }
        if (fn->decl != NULL && fn->decl->static_of != NULL &&
            fn->info_name != NULL) {
            /* A static method runs as a task with a minted name; it shows as
             * written, `P.make`. */
            if (out_len != NULL) {
                *out_len = (uint32_t)strlen(fn->info_name);
            }
            return fn->info_name;
        }
        if (out_len != NULL) {
            *out_len = fn->name_len;
        }
        return fn->name;
    }
    return NULL;
}

bool
velo_lang_debug_frame_position(const struct vm_state_s *vm, int frame,
                               uint32_t *out_line, uint32_t *out_col,
                               const char **out_path)
{
    const vm_frame_t *f = debug_frame_at(vm, frame);
    if (f == NULL) {
        return false;
    }
    /* `pc` is where the frame RESUMES. For the INNERMOST frame that is the
     * stopping instruction itself (the BREAK arm wrote it back before returning
     * PAUSE), so the lookup is exact and agrees with the stop event. For every
     * OUTER frame it is the instruction AFTER the CALL, so the lookup steps
     * back to the CALL — exactly as the fault reporter above positions a
     * faulting site.
     *
     * MEASURED INERT over today's emitter, and the header says so at length: no
     * statement form ends with its CALL, and positions are stamped per
     * STATEMENT, so the resume point shares the CALL's row. Kept as the
     * structurally correct lookup rather than removed, the way the compiler's
     * own `cc_resolve_tvar` fence is. */
    size_t at = f->pc;
    if (frame + 1 < vm->nframes && at > 0) {
        at--;
    }
    return velo_chunk_position(f->chunk, at, out_line, out_col, out_path);
}
