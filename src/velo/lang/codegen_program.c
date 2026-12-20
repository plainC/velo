/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* Whole-unit assembly: the `--emit-module` surface (EMB3), the system-header
 * and stdlib inclusion, emit_native_program / emit_program (everything one
 * unit emits, in order), codegen_emit (the resolved-AST contract check, the
 * prune, the type check and the cg_t lifetime), and the three PUBLIC entry
 * points velo_lang_codegen_c / _lib / _module. Split out of codegen_stmt.c;
 * see that file's header for the family. */

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h" /* the C-expression AST is bump-allocated */
#include "velo/lang/ast.h"
#include "velo/lang/ast_imports.h"  /* the emit's import scope */
#include "velo/lang/ast_verify.h"   /* the resolved-AST contract, Debug-only */
#include "velo/lang/capture_plan.h" /* every lambda's captures */
#include "velo/lang/checkstats.h"
#include "velo/lang/codegen.h" /* the public entry points defined here */
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_plan_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/escape.h"         /* region roots, scope trace */
#include "velo/lang/extern_plan.h"    /* the recorded @extern plan */
#include "velo/lang/file_park_plan.h" /* the file latch's sites */
#include "velo/lang/front_stack.h"
#include "velo/lang/mangle.h" /* the joint every minted name is built on */
#include "velo/lang/meta.h"
#include "velo/lang/native.h"         /* velo_lang_native_at (@native rows) */
#include "velo/lang/prune.h"          /* velo_lang_prune_apply */
#include "velo/lang/recursion_plan.h" /* the guard points */
#include "velo/lang/scratch_file.h"   /* the portable header capture */
#include "velo/lang/type.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"
#include "velo/lang/waits.h" /* velo_lang_program_pipe_latched */
#include "velo/text_out.h"
#include "velo/types.h"

/* True if any entry declares an argument: the fills live in a prologue no walk
 * of a body can see. @p list_only asks about the `List[str]` form. */
static bool
program_entry_args(cg_t *cg, bool list_only)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        const velo_ast_node_t *p =
            d->kind == VELO_AST_TASK_DECL ? entry_args_param(cg, d) : NULL;
        if (p != NULL && (!list_only || entry_args_is_list(p))) {
            return true;
        }
    }
    return false;
}

/* `#include <angle>`, exactly once per program — the general
 * dedup. @p angle is a
 * string LITERAL (its own strlen() is safe, unlike an extern row's
 * borrowed source slice — see cg_sys_header_seen's doc comment), spelled
 * WITH its brackets, e.g. "<string.h>". Every one of this file's own fixed
 * system-header pushes goes through this rather than a bare `cx_push`, so
 * emit_native_program's several independent feature conditions (strings,
 * `@extern` runtime glue, async, a module's factory calloc, print, math)
 * — more than one of which can be true for the same program — and a
 * user's own `@extern[header="<...>"]` row (emit_extern_includes, which
 * consults the SAME registry) can never each reach for the identical
 * header believing themselves the only one. */
static void
emit_sys_include(cg_t *cg, cx_node_t *seq, const char *angle)
{
    /* cg->prog positions a (practically unreachable — see
     * cg_sys_header_seen's doc comment) overflow here: this file's fixed
     * pushes are a closed set of 8, nowhere near the 64-slot cap by
     * themselves. */
    if (!cg_sys_header_seen(cg, cg->prog, angle, strlen(angle))) {
        cx_push(cg, seq, cx_textf(cg, "#include %s\n", angle));
    }
}

/* `#include <stdlib.h>` specifically — named for the four call sites the
 * review round found duplicating it (a string/list/set/dict program's
 * calloc-backed containers, `@extern` runtime glue's arg-block calloc, an
 * async program's child-task calloc, and a module unit's factory calloc).
 * A thin wrapper over emit_sys_include; see its doc comment for the full
 * mechanism. */
static void
emit_stdlib_once(cg_t *cg, cx_node_t *seq)
{
    emit_sys_include(cg, seq, "<stdlib.h>");
}

/* `#include "<bare>"` — the QUOTED-header sibling of emit_sys_include, for
 * a PROJECT-RELATIVE header (e.g. "velo/timer.h") rather than a standard
 * one. @p bare is the header text WITHOUT its surrounding quotes; this is
 * also the exact slice emit_extern_includes computes for a QUOTED
 * `@extern[header="<...>"]` row (ext.header + 1 / ext.header_len - 2,
 * stripping only the source's own velo-string quotes — see its own doc
 * comment) — the SAME registry key
 * on both sides is what lets a fixed push here and a user's own extern row
 * naming the identical project header dedupe against each other.
 *
 * A quoted header can collide with a fixed push: `datetime.velo`'s
 * extern names `header="velo/timer.h"` — the SAME header
 * emit_native_program's `native_has_async` block pushes, and `http.velo`
 * imports `datetime` into an async program. `check_emit_deterministic`'s
 * duplicate-`#include` sweep catches a miss. */
static void
emit_sys_include_quoted(cg_t *cg, cx_node_t *seq, const char *bare)
{
    if (!cg_sys_header_seen(cg, cg->prog, bare, strlen(bare))) {
        cx_push(cg, seq, cx_textf(cg, "#include \"%s\"\n", bare));
    }
}

/* The C type of an error union's ok MEMBER in its `velo_cgeu_*` typedef —
 * the ok half's own native type, or the `uint8_t` UNIT of a
 * `None ! E`, which has no ok value (eu_ok_is_none). The ONE spelling for
 * both typedef loops below (the builtin families and the task returns). */
static void
emit_eu_ok_member_type(cg_t *cg, uint16_t mod, const struct velo_lang_type *ut)
{
    if (eu_ok_is_none(ut)) {
        fputs("uint8_t ", cg->out);
        return;
    }
    const struct velo_lang_type *ok = eu_ok_type(ut);
    emit_native_type(cg, mod, ctype_of_type(ok), ok != NULL ? ok->sdecl : NULL,
                     ok);
}

/* The error-union typedefs emitted so far (emit_native_program): one per
 * distinct emitted NAME. */
typedef struct {
    const struct velo_lang_type **seen;
    size_t n;
    size_t cap;
} eu_typedef_set_t;

/* Emit @p t's `velo_cgeu_*` typedef into @p set unless one of the same name
 * is out already (eu_emits_same_typedef); false when out of memory. */
static bool
eu_typedef_once(cg_t *cg, eu_typedef_set_t *set, uint16_t mod,
                const struct velo_lang_type *t)
{
    for (size_t k = 0; k < set->n; k++) {
        if (eu_emits_same_typedef(cg, set->seen[k], t)) {
            return true;
        }
    }
    if (set->n == set->cap) {
        size_t ncap = set->cap == 0 ? 32 : set->cap * 2;
        const struct velo_lang_type **g =
            (const struct velo_lang_type **)realloc((void *)set->seen,
                                                    ncap * sizeof *g);
        if (g == NULL) {
            return false;
        }
        set->seen = g;
        set->cap = ncap;
    }
    set->seen[set->n++] = t;
    fputs("typedef struct {\n    int32_t velo__is_err;\n    ", cg->out);
    emit_eu_ok_member_type(cg, mod, t);
    fputs("velo__ok;\n    velo_cgproto velo__err;\n} ", cg->out);
    emit_eu_cname(cg, t);
    fputs(";\n\n", cg->out);
    /* The container slot's cell, a tuple's (results are immutable, so a
     * shared arena copy is unobservable); its OOM value is a zeroed static
     * the latch has already doomed. A unit nothing stores a union in drops
     * it (the helper GC), so a strict host sees no unused function. */
    cg_gc_begin(cg);
    fputs("static inline ", cg->out);
    emit_eu_cname(cg, t);
    fputs(" *\n", cg->out);
    emit_eu_cname(cg, t);
    fputs(VELO_MANGLE_JOINT_INTERNAL "new(velo_arena_t *velo__a, ", cg->out);
    emit_eu_cname(cg, t);
    fputs(" velo__v)\n{\n    ", cg->out);
    emit_eu_cname(cg, t);
    fputs(" *velo__p = velo_cgalloc(velo__a, sizeof *velo__p);\n"
          "    if (velo__p == NULL) {\n        static ",
          cg->out);
    emit_eu_cname(cg, t);
    fputs(" velo__z;\n        return &velo__z;\n    }\n"
          "    *velo__p = velo__v;\n    return velo__p;\n}\n\n",
          cg->out);
    cg_gc_end(cg);
    return true;
}

/* The walk that emits each `await h ! TaskFault` view's union typedef, in an
 * await or a select arm. */
typedef struct {
    cg_t *cg;
    eu_typedef_set_t *set;
    uint16_t mod;
    bool oom;
} eu_view_scan_t;

static velo_ast_visit_t
eu_view_typedef_visit(const velo_ast_node_t *n, void *ctx)
{
    eu_view_scan_t *vs = ctx;
    const struct velo_lang_type *vt = await_is_fault_view(n) ? n->rtype
                                      : case_is_fault_view(n)
                                          ? select_case_bound_type(n)
                                          : NULL;
    if (vt != NULL && !eu_typedef_once(vs->cg, vs->set, vs->mod, vt)) {
        vs->oom = true;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Every union nested in @p t (a List element, a Dict value, a tuple
 * position, a function's return, an optional's payload): a stored result
 * names a union no declaration returns. The twin of codegen_eq.c's
 * type_holds_stored_eu (the same positions and depth). */
static bool
eu_nested_typedefs(cg_t *cg, eu_typedef_set_t *set, uint16_t mod,
                   const struct velo_lang_type *t, int depth)
{
    t = tsubst_resolve(t);
    if (t == NULL || depth > 16) {
        return true;
    }
    if (t->kind == VELO_LT_ERRUNION && !eu_typedef_once(cg, set, mod, t)) {
        return false;
    }
    if (t->kind == VELO_LT_STRUCT || t->kind == VELO_LT_ENUM ||
        t->kind == VELO_LT_SUM) {
        return true; /* a nominal type's members are its own decl's */
    }
    if (!eu_nested_typedefs(cg, set, mod, t->elem, depth + 1) ||
        !eu_nested_typedefs(cg, set, mod, t->key, depth + 1)) {
        return false;
    }
    for (uint32_t i = 0; t->elems != NULL && i < t->nelems; i++) {
        if (!eu_nested_typedefs(cg, set, mod, t->elems[i], depth + 1)) {
            return false;
        }
    }
    return true;
}

static velo_ast_visit_t
eu_nested_visit(const velo_ast_node_t *n, void *ctx)
{
    eu_view_scan_t *vs = ctx;
    if (n->rtype != NULL &&
        !eu_nested_typedefs(vs->cg, vs->set, vs->mod, n->rtype, 0)) {
        vs->oom = true;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Does any struct or composite key a Set or a Dict by value? Then the keyed-ops
 * block (emit_native_struct_keyed_ops) declares its `__eq__` / `__hash__` with
 * the error latch, so the latch must be threaded to every method too. Read by
 * emit_native_program at the native_has_fallible latch and, through the same
 * two program_uses_struct_*_of walks, at the keyed-ops emission loop. */
static bool
program_keys_struct_by_value(const cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL && !decl_is_extern(d) &&
            (program_uses_struct_set_of(cg, d) ||
             program_uses_struct_dict_of(cg, d))) {
            return true;
        }
    }
    /* a composite-keyed family takes the latch too */
    return program_keys_composite((cg_t *)cg);
}

/* A `with Domain(session=)` anywhere in the program: its emitted bind
 * (emit_async_domain_block) calls velo_oslang_domain_bind, whose header a
 * program reaching no `os` @native row would otherwise miss. */
static velo_ast_visit_t
domain_session_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    return n->kind == VELO_AST_WITH && velo_ast_with_session(n) != NULL
               ? VELO_AST_VISIT_STOP
               : VELO_AST_VISIT_DESCEND;
}

static bool
program_has_domain_session(const cg_t *cg)
{
    return velo_ast_visit(cg->prog, domain_session_visit, NULL);
}

static void
emit_native_program(cg_t *cg)
{
    /* The feature-latch block is a build-once precompute too: each latch is
     * read under every later per-instantiation binding. */
    tsubst_assert_unbound();
    cg->native_has_structs = program_has_structs(cg);
    cg->native_has_arrays = program_has_native_arrays(cg);
    cg->native_has_lists = program_has_native_lists(cg);
    cg->native_has_sets = program_has_native_sets(cg);
    cg->native_has_dicts = program_has_native_dicts(cg);
    cg->native_has_dicts_ii = program_has_native_dicts_ii(cg);
    cg->native_has_protocols = program_has_protocols(cg);
    cg->native_has_errunions = program_has_errunions(cg);
    cg->native_has_strings = program_has_native_strings(cg);
    if (program_entry_args(cg, false)) {
        /* `main(args: str)`'s parameter is a native string that NO WALK OF THE
         * BODY can see: the prologue mints it with velo_cg_extern_str before
         * the first statement, so a program whose only string is `args` (`print
         * (args)` and nothing else) would emit that call with neither the
         * string helpers nor their includes. Latched here with its siblings,
         * where the include block can still read it.
         *
         * IT ALSO BUYS THE ARENA, which the prologue's velo_cg_extern_str
         * needs by name: native_uses_arena is a disjunction over these latches
         * and native_has_strings is one of its terms, so setting this declares
         * `velo__arena` too. That is why there is no second latch here — one
         * more would be a second axis for one fact, which is how a member and
         * its reader come to disagree. */
        cg->native_has_strings = true;
    }
    if (program_entry_args(cg, true)) {
        /* `main(args: List[str])`: the CONTAINER is a
         * native list that no walk of the body can see either, for the exact
         * same reason as the `native_has_strings` latch just above — the
         * prologue (sync local or async start-once fill, either way through
         * emit_entry_argv_list_fill) mints it before the first statement, so
         * a program whose only list is `args` (`print(len(args))` and
         * nothing else) needs velo_cglist_i64_new/_append and their include
         * latched here too. */
        cg->native_has_lists = true;
    }
    /* Latched HERE, with its siblings, and not while the typedefs are written:
     * the #include block is emitted BEFORE them, so a flag set at emission
     * time arrives too late to add velo/arena.h — which is how a program whose
     * only by-pointer value was a RETURNED tuple came to emit
     * `velo_cgtupN_new` calling an undeclared velo_arena_alloc. */
    cg->native_has_tuples = program_has_native_tuples(cg);
    cg->native_has_math = program_has_native_math(cg);
    cg->native_has_floats = program_has_native_floats(cg);
    cg->native_has_flags_in = program_has_flags_in(cg);
    cg->native_has_bitcmp_guard = program_has_bitcmp_guard(cg);
    cg->native_has_selfcmp_guard = program_has_selfcmp_guard(cg);
    cg->native_has_boolcmp_guard = program_has_boolcmp_guard(cg);
    cg->native_has_range = program_has_native_range(cg);
    cg->native_has_hash = program_has_hash(cg);
    cg->native_has_format = program_has_format(cg);
    cg->native_has_print = program_has_print(cg);
    cg->native_has_str_render = program_has_str_render(cg);
    cg->native_has_long_lits = program_has_long_literal(cg);
    cg->native_has_print_file = program_has_print_file(cg);
    cg->native_has_files = program_has_files(cg);
    cg->native_has_open = program_has_open(cg);
    /* The closure registry was populated in emit_program (before gating). */
    cg->native_has_closures = cg->nlambdas > 0 || cg->nvalue_tasks > 0;
    cg->native_has_any = program_has_any_param(cg) || program_has_sum_decl(cg);
    /* program_has_async is SYNTACTIC (task_is_async); a task that is
     * async only EFFECTIVELY — via a complex-extern call (S7b) — still
     * lowers as a state machine with the full nursery/timer machinery,
     * so the includes latch must see it too (the axis-sweep reader the
     * emit-check caught: velo_nursery_t with no nursery.h). */
    cg->native_has_async =
        program_has_async(cg) || program_calls_complex_extern(cg);
    cg->native_has_futures =
        program_has_futures(cg) || program_calls_complex_extern(cg);
    cg->native_has_arg_regions = program_spawns_byref_arg(cg);
    cg->native_has_byref_chan = program_has_byref_chan(cg);
    cg->native_has_sockets = program_has_sockets(cg);
    cg->native_has_channels = program_has_channels(cg);
    cg->native_has_shared = program_has_shared(cg);
    cg->native_has_served = program_has_served(cg);
    cg->native_has_emit = program_has_emit(cg);
    if (cg->native_has_emit) {
        /* The pair argument names a channel and the host applies local
         * sends — the chan machinery is in play even if no other chan
         * op appears in the program's own text. */
        cg->native_has_channels = true;
    }
    cg->native_has_domain_deadline = program_has_bounded_domain(cg);
    cg->native_has_placed_spawn = program_has_placed_spawn(cg);
    if (cg->native_has_sockets) {
        /* Sockets exchange string frames + build "echo: " + msg, so the string
         * helpers (and the arena) are needed; their ops are fallible (latch on
         * a failed connect/recv). */
        cg->native_has_strings = true;
    }
    if (cg->native_has_files) {
        /* lines() reads through the core File API into a native List[str], so
         * the list + string helpers (and the arena) are always needed. */
        cg->native_has_lists = true;
        cg->native_has_strings = true;
    }
    if (cg->native_has_dicts) {
        /* A str-keyed dict uses velo_cgstr keys — and a **kwargs dict is built
         * from velo_cgstr_lit with no CT_STRING AST node — so the string
         * helpers (and their system includes) are always needed alongside the
         * dict. */
        cg->native_has_strings = true;
    }
    if (cg->native_has_errunions) {
        /* An emitted error STRUCT's str FIELD (IoError's path, ValueError's
         * text — both ambient decls carry one by construction) references
         * velo_cgstr even when no str EXPRESSION appears anywhere. ROOT
         * CAUSE: program_has_native_strings walks statement/expression
         * trees (program_any_fn visits a struct's METHOD container,
         * d->b->items) and never sees any struct's FIELD types (d->items)
         * — this blanket covers the only reachable case today (the
         * ambient decls, whose str field is filled by generated glue); a
         * future str-fielded struct emitted with no str expression would
         * hit the same gap. */
        cg->native_has_strings = true;
    }
    cg->native_has_extern_rt = program_declares_runtime_extern(cg);
    cg->native_has_refusable_extern = program_calls_refusable_extern(cg);
    cg->native_has_fallible =
        program_has_fallible(cg) || cg->native_has_sockets ||
        program_has_tls(cg) || program_calls_runtime_extern(cg) ||
        cg->native_has_refusable_extern || program_has_print_file(cg) ||
        program_has_generator(cg) || cg->native_has_pipe ||
        cg_has_file_sites(cg) || program_keys_struct_by_value(cg) ||
        program_any_fn(cg, node_has_timed_recv);
    /* A send or `x.deepcopy()` whose value may be refused per value
     * (DEC-ND-6) latches the refusal as the statement's fault (an awaited or
     * selected result needs a spawn, which latches on its own). A belt for
     * the deepcopy: the File / Socket site that makes a refusal possible
     * usually makes the program fallible already. */
    if (!cg->native_has_fallible && program_has_refusal_capable(cg) &&
        (program_any_fn(cg, node_has_chan_send) ||
         program_any_fn(cg, node_has_deepcopy))) {
        cg->native_has_fallible = true;
    }
    /* A HOSTED unit that allocates is fallible whether or not its source
     * contains a fallible operation (H3), and the reason is the ONE failure a
     * module command could not otherwise contain.
     *
     * velo_cgalloc's unbound arm is velo_cgalloc_die (velo/lang/cgobj.h): with
     * no latch to ride, an arena OOM reports on stderr and `_Exit`s the
     * PROCESS. That is the right answer for a standalone program — the
     * alternative there is a NULL that the next statement dereferences, or a
     * zero result printed with exit 0 — but a module unit is dispatched INSIDE
     * a host, and in the `--shell` process that `_Exit` ends the whole
     * session rather than the command that ran out of memory. It was reachable
     * for exactly the shape a shell command usually is: a program with no
     * fallible operation, whose entry therefore bound NULL (emit_err_bind) even
     * though it allocated on every line.
     *
     * The containment needs no new mechanism, because the fallible lowering is
     * TOTAL rather than per-operation: with a latch bound, every statement is
     * emitted under `if (*velo__err == VELO_SUCCESS)` and followed by a fault
     * edge, so a latched OOM skips the rest of the body and reaches
     * `terminate:` — the task ends, the host's velo_task_drive returns, and the
     * session serves the next command. The cost is one `velo_error_code_t` in
     * the task struct and the guards, on units that are dispatched rather than
     * run as a process.
     *
     * SCOPED TO MODULE MODE ON PURPOSE. `--emit-c` keeps the die arm (E3's
     * design for an infallible standalone program is unchanged), and
     * `--emit-lib` is a separate question: its wrapper has a fault
     * out-parameter but its host is not a session, so widening it there wants
     * its own change and its own pin.
     *
     * The OOM reaches the caller like every other fault in a module command:
     * through the entry's result slot (velo_module_result_t). */
    if (cg->module_mode && (native_uses_arena(cg) || cg->native_has_print)) {
        /* A print too: a stage's reader may go, and the fault edge is how a
         * task that cannot park ends (velo_cg_print_put). */
        cg->native_has_fallible = true;
    }
    /* THE RECURSION GUARD'S FORM (cg_call_needs_depth_guard). A fallible
     * program latches `call depth exceeded` and unwinds. An infallible one
     * with nothing to unwind ends the process with the fault line instead,
     * which costs it no latch; with a spawn, defer or `with` block it is made
     * fallible so that cleanup runs, and with a lambda too (a guard in its
     * body has no position for the line). A module unit is made fallible (its
     * host outlives it). A library unit gets no guard at all: its @export runs
     * on its host's threads, which set no stack floor. */
    cg->native_depth_fatal = false;
    if (!cg->native_has_fallible && !cg->lib_mode && program_can_recurse(cg)) {
        if (cg->module_mode || program_refuses_fatal_guard(cg)) {
            cg->native_has_fallible = true;
        } else {
            cg->native_depth_fatal = true;
        }
    }
    cg->native_has_chan_close = program_any_fn(cg, node_has_chan_close);
    cg->native_has_chan_mint_hold = program_any_fn(cg, node_has_chan_mint_hold);
    cg->native_has_total_match = program_any_fn(cg, node_has_total_match);

    /* main's return type picks the result kind the host driver prints; whether
     * main itself is a Domain owner picks its tier (messaging vs plain). */
    cg_ctype_t mret = CT_INT;
    bool main_is_owner = false;
    bool main_is_char = false;
    bool main_is_errunion = false;
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && is_main_task(d)) {
            mret = task_ret_ctype(cg, d);
            main_is_owner = task_is_owner_shape(cg, d->mod_id, d);
            main_is_errunion = mret == CT_ERRUNION;
            /* A char main rides CT_INT (char has no ctype of its own), so
             * the RENDER kind must consult the return TYPE — the OK half's,
             * for a FALLIBLE main: eu_ok_type unwraps `T ! E` to
             * `T` (NULL, hence no match below, when mrt is not one). */
            const struct velo_lang_type *mrt = task_ret_type(d);
            const struct velo_lang_type *mokt =
                main_is_errunion ? eu_ok_type(mrt) : mrt;
            main_is_char = mokt != NULL && mokt->kind == VELO_LT_CHAR;
        }
    }
    /* The RENDER kind is the OK half's for a fallible main — the driver reads
     * `.velo__ok` there, never `velo__result` as a bare scalar (see
     * VELO_CG_MAIN_ERRUNION in codegen_driver.c). eu_ok_ctype resolves `T ! E`
     * to `T`'s ctype (CT_OTHER, hence 'I' below, when mret is not one — never
     * reached, since this arm is guarded on main_is_errunion). */
    /* The error line renders through the walker. */
    cg->native_has_main_error = main_is_errunion;
    for (size_t i = 0; cg->module_mode && i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && is_entry_task(cg, d) &&
            task_ret_ctype(cg, d) == CT_ERRUNION) {
            cg->native_has_main_error = true;
        }
    }
    cg_ctype_t mret_ok = main_is_errunion
                             ? eu_ok_ctype(task_ret_type(find_main_task(cg)))
                             : mret;
    /* A `-> None ! E` main renders its ok half as a None main
     * does: 'N', whose driver arm reads no value (the unit ok member is no
     * result -- eu_ok_is_none). */
    if (main_is_errunion && eu_ok_is_none(task_ret_type(find_main_task(cg)))) {
        mret_ok = CT_VOID;
    }
    int kind = mret_ok == CT_FLOAT  ? 'F'
               : mret_ok == CT_BOOL ? 'B'
               : main_is_char       ? 'C' /* render as UTF-8, like the VM */
               : mret_ok == CT_VOID ? 'N' /* a None/result-less main */
                                    : 'I';

    cx_node_t *pre = cx_seq(cg);
    cx_push(cg, pre, cx_source_license(cg));
    cx_push(cg, pre,
            cx_text(cg, "/* Generated from domain.velo by the C backend "
                        "(codegen.c). */\n"));
    cx_push(cg, pre,
            cx_text(cg, cg->lib_mode
                            ? "/* A LIBRARY unit (--emit-lib): no driver "
                              "`main`. Each `@export` task\n"
                              " * has a C entry point at the bottom of this "
                              "file, declared by the\n"
                              " * generated header included below. */\n"
                            : "/* Native-typed: `main` is a Velo task over "
                              "native C types; helpers are\n"
                              " * plain typed functions; structs are C "
                              "structs. */\n"));
    /* First, unconditionally: no `a * b + c` anywhere in the unit (inline
     * runtime headers included) may become a fused multiply-add, which
     * would round once where the VM rounds twice. */
    cx_push(cg, pre, cx_text(cg, "#include \"velo/lang/fp_contract.h\"\n"));
    emit_sys_include(cg, pre, "<stdbool.h>");
    emit_sys_include(cg, pre, "<stdint.h>");
    if (cg->native_has_math) {
        emit_sys_include(cg, pre, "<math.h>");
    }
    if (cg->native_has_strings) {
        /* the string helpers mirror native.c: memcmp/memcpy + toupper/tolower/
         * isspace, and the str()/int()/float() conversions use snprintf +
         * strtoll/strtod (errno), so the generated bytes match the
         * interpreters exactly. */
        emit_sys_include(cg, pre, "<ctype.h>");
        emit_sys_include(cg, pre, "<errno.h>");
        emit_sys_include(cg, pre, "<stdio.h>");
        emit_stdlib_once(cg, pre);
        emit_sys_include(cg, pre, "<string.h>");
    }
    if (cg->native_has_print && !cg->native_has_strings) {
        /* The print helper (velo__render_print) writes its line with fwrite.
         * The native_has_strings block above already includes <stdio.h>; add it
         * here for a print that uses no strings. */
        emit_sys_include(cg, pre, "<stdio.h>");
    }
    if (cg->native_has_print) {
        /* Where print goes (EMB4): velo_lang_print_stream() answers stdout for
         * a standalone program and the host's stream when one is installed —
         * which is how a velo-written shell command's output reaches the
         * dispatcher's `FILE *out`. UNLIKE every other runtime header emitted
         * here this one is NOT header-only: the slot must be ONE object shared
         * with the installer's translation unit, so the generated unit links
         * velo_lang for it (a plugin resolves it from the host, like every
         * other velo_* it calls). Gated on print alone (node_has_print also
         * matches a `file=` print). */
        cx_push(cg, pre,
                cx_text(cg, "#include \"velo/lang/print_stream.h\"\n"));
    }
    if (cg->native_has_print || cg->native_has_main_error ||
        cg->native_has_str_render) {
        /* THE walker every print line renders through, and
         * main's error line (S4): the helpers declared ahead of the bodies
         * take its descriptor/sink types, and the tables after the bodies
         * are its instances. Header-only (static inline). */
        cx_push(cg, pre, cx_text(cg, "#include \"velo/lang/render.h\"\n"));
    }
    if (cg->trace_gen) {
        /* --trace-gen: the out-of-line trace writer every
         * emitted generator hook calls. Only under the flag, so a shipped
         * unit's text is unchanged. */
        cx_push(cg, pre, cx_text(cg, "#include \"velo/lang/gen_trace.h\"\n"));
    }
    /* The header declaring each `@native` row's C function. WITHOUT THIS a
     * well-formed native call emits `velo_bit_popcount64(255)` with nothing in
     * scope: under default user flags that is an implicit declaration
     * returning int, silently truncating a 64-bit result — and the parity case
     * only passed because importing `bits` happens to drag in fallible tasks,
     * which pull cgrt.h in for an unrelated reason. Luck, not coverage.
     * Scanned over DECLARATIONS rather than call sites: an import in scope is
     * enough to include a header, and it needs no callee resolution here.
     *
     * THROUGH THE SHARED cg_sys_header_seen REGISTRY,
     * not a local array: a `@native` row's `cheader` is a bare, already-
     * quote-free string (see `emit_sys_include_quoted`'s own doc comment for
     * the shared bare-key convention `emit_extern_includes` and this file's
     * other fixed pushes all use), so it can equally collide with THOSE —
     * measured live: `datetime`'s `realtime_ns` row names `header=
     * "velo/timer.h"`, the SAME header `native_has_async`'s own fixed push
     * (below) names, and a purely-local dedup here had no way to see that
     * later collision (this loop runs BEFORE the async block, so its own
     * push always "won" and the async block's `emit_sys_include_quoted`
     * had no record of it). A local array could grow to cover this ONE
     * pairing, but the shared registry is the one copy of "have we already
     * written this header" and every other emission site already defers to
     * it — a second one here is exactly the drift class the registry
     * exists to close. */
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        int row = velo_lang_meta_native_index(d);
        if (row < 0) {
            continue;
        }
        const char *h = velo_lang_native_at(row)->cheader;
        if (h == NULL) {
            continue;
        }
        if (cg_sys_header_seen(cg, d, h, strlen(h))) {
            continue;
        }
        cx_push(cg, pre, cx_textf(cg, "#include \"%s\"\n", h));
    }
    cx_push(cg, pre, cx_text(cg, "#include \"velo/task.h\"\n"));
    if (cg->native_has_extern_rt) {
        /* The dispatch primitives + calloc for the arg blocks + the
         * no-scheduler stderr line + string.h for velo__extern_strdup
         * (whose own emission rides the narrower per-declaration
         * predicate). stdio/stdlib/string may already be here via other
         * latches (native_has_strings) or a user's own `@extern` row —
         * all three go through emit_sys_include/emit_stdlib_once rather
         * than a bare push, so a second copy never ships even though a
         * compiler would have tolerated one (header guards). */
        emit_sys_include(cg, pre, "<stdio.h>");
        emit_stdlib_once(cg, pre);
        emit_sys_include(cg, pre, "<string.h>");
        cx_push(cg, pre, cx_text(cg, "#include \"velo/extern_pool.h\"\n"));
    }
    if (cg->native_has_refusable_extern) {
        emit_sys_include_quoted(cg, pre, "velo/lang/simlang.h");
    }
    if (native_uses_arena(cg)) {
        cx_push(cg, pre, cx_text(cg, "#include \"velo/arena.h\"\n"));
    }
    /* The int_ops.h leaf, UNCONDITIONALLY: every runtime int
     * `+ - *` and unary `-` is a call to its wrapping velo_lang_iadd / isub /
     * imul / ineg (cg_int_wrap_fn), and a for-range count to
     * velo_lang_irange_len, so nearly every program needs it and
     * a latch that missed one emission path would be uncompilable C (an
     * undeclared helper). cgrt.h includes it too; its guard makes the second
     * copy inert, and an unused static-inline leaf costs nothing. */
    cx_push(cg, pre, cx_text(cg, "#include \"velo/lang/int_ops.h\"\n"));
    /* The coop-loop yield rule, unconditionally for the same reason: a leaf
     * of two standard headers, and no latch can disagree with the emitter
     * about which task declares `velo__coop`. */
    cx_push(cg, pre, cx_text(cg, "#include \"velo/lang/coop_tick.h\"\n"));
    if (cg->native_has_fallible || cg->native_has_math ||
        cg->native_has_range || cg->native_has_flags_in ||
        cg->native_has_hash || cg->native_has_chan_cap ||
        cg->native_has_chan_close || cg->native_has_chan_mint_hold ||
        cg->native_has_bitcmp_guard || cg->native_has_selfcmp_guard ||
        cg->native_has_boolcmp_guard || cg->native_has_total_match ||
        cg->native_depth_fatal) {
        /* The arena-free codegen runtime: checked arithmetic (`//`, `%`, `**`,
         * `<<`, `>>`, float `/`), scalar abs/min/max, the by-value range, and
         * the built-in fault latch velo_cgfault — fixed, program-independent
         * static-inline helpers, included rather than expanded. Its integer
         * formulas share velo/lang/int_ops.h with the VM, so the two backends
         * cannot drift.
         *
         * native_has_bitcmp_guard adds ONE more reason: a `(x &
         * C) == C2` comparison's velo_cgbitcmp_opaque call, which otherwise
         * has no other latch forcing this header for an infallible,
         * math-free, range-free program. native_has_selfcmp_guard is the same
         * reason for the same call's OTHER shape: a self-comparison (`a == a`,
         * `(x & y) == (x & y)`) with no literal operand at all.
         * native_has_boolcmp_guard is the same call widening the bool side of a
         * bool/int comparison. native_depth_fatal is the recursion guard's
         * fatal form, velo_lang_call_depth_end.
         *
         * The two CHANNEL latches belong here because cgrt.h also holds
         * velo_cgchan_new_cap / velo_cgchan_send_checked / velo_cgchan_close.
         * They were missing: a minimal bounded program (a Chan(N) mint plus
         * sends and nothing else) emitted a call to velo_cgchan_new_cap with
         * no declaration in scope — uncompilable C. Only luck hid it, since
         * examples/chan_bounded.velo pulls cgrt.h in through other features
         * and count_native.sh checks that emission SUCCEEDS, never that the
         * emitted C compiles (reviewer-found, pre-existing). */
        cx_push(cg, pre, cx_text(cg, "#include \"velo/lang/cgrt.h\"\n"));
    }
    if (cg->native_has_arrays) {
        /* The Array storage block + its four dtype accessors. Pulls cgobj.h
         * (velo_cgalloc_aligned) and cgrt.h (velo_cgfault) itself, and
         * `velo/lang/dtype.h` — the leaf the VM and the checker read the SAME
         * conversions out of, which is what makes an F16 store the same bits
         * on both backends. */
        cx_push(cg, pre, cx_text(cg, "#include \"velo/lang/cgarray.h\"\n"));
    }
    if (cg_program_has_par(cg)) {
        /* a parallel comprehension's fan-out (codegen_par.c); cgpar.h
         * pulls what the emitted wrapper uses (malloc, the arena) */
        cx_push(cg, pre, cx_text(cg, "#include \"velo/lang/cgpar.h\"\n"));
    }
    if (cg->native_has_strings || cg->native_has_lists || cg->native_has_sets ||
        cg->native_has_dicts || cg->native_has_dicts_ii ||
        program_has_struct_graph_copy(cg) || program_has_handle_moves(cg) ||
        native_uses_arena(cg) || cg->native_has_closures) {
        /* native_has_closures: every registered signature's
         * crossing-copy entry points (velo_cgclosure_copy_<m>, the List /
         * Dict-of-<m> dups) thread a velo_cgdict_ii seen-map, and a
         * capture-less program reaches the arena through nothing else. */
        /* The arena-backed codegen runtime: the native string type + builtins,
         * List[int]/Set[int], Dict[str,int]/Dict[int,int], and the
         * double<->slot pun. Fixed static-inline helpers in a self-contained
         * header, included rather than expanded. (files/sockets force
         * native_has_strings, so their glue's velo_cgstr use is covered; a
         * struct-graph copy uses the velo_cgdict_ii src->copy map.)
         *
         * The last disjunct is the CHECKED ALLOCATION:
         * velo_cgalloc lives here, and a program can reach the arena with no
         * string and no container at all — a struct-only one allocates every
         * `S(...)` out of it. Without this it emitted a raw velo_arena_alloc
         * and dereferenced the NULL. Unused inline helpers cost nothing:
         * static inline does not warn and the linker never sees them. */
        cx_push(cg, pre, cx_text(cg, "#include \"velo/lang/cgobj.h\"\n"));
    }
    if (cg->native_has_dicts || cg->native_has_dicts_ii) {
        /* The Dict merge (`|`, `|=`, `update`) over cgobj.h's dicts. */
        cx_push(cg, pre, cx_text(cg, "#include \"velo/lang/cgdict_bulk.h\"\n"));
    }
    if (cg->native_has_format || cg->native_has_floats) {
        /* The three velo_cg_format_* wrappers and/or
         * velo_lang_float_shortest_repr, str(x)'s and a bare
         * `print(x)`'s shared shortest-round-trip float renderer. Declares
         * `struct velo_cgstr` by forward reference only; cgobj.h (pulled in
         * above by native_has_strings, which a format() call always sets —
         * its spec argument and its own return are both str) supplies the
         * real definition when one is needed. native_has_floats is the one
         * that matters for a program with no string at all: a bare
         * `print(0.1)` reaches velo_lang_float_shortest_repr through
         * render.h (which includes this header itself),
         * so this include is str()/format()'s. */
        cx_push(cg, pre, cx_text(cg, "#include \"velo/lang/formatlang.h\"\n"));
    }
    cx_write(cg, pre);
    emit_extern_includes(cg); /* the C headers @extern[header=...] names */
    cx_node_t *pre2 = cx_seq(cg);
    /* print() renders each line through render.h's walker by the arguments'
     * descriptors — <stdio.h>, velo/lang/print_stream.h and
     * velo/lang/render.h (all included above); no boxed value headers. A file=
     * print writes through velo_cg_put, which uses the File API pulled in below
     * by native_has_files. */
    if (cg->native_has_files ||
        (cg->native_has_print && cg->native_has_fallible)) {
        /* The fixed file glue (stdin/lines/open/write/put, and the print sink
         * a latched unit faults through); cgfile.h pulls the core File API
         * (velo/lang/file.h) + cgobj.h + cgrt.h itself. */
        cx_push(cg, pre2, cx_text(cg, "#include \"velo/lang/cgfile.h\"\n"));
    } else if (cg->native_has_set_stdio) {
        /* The call marks (velo_stdio_call_*) of a program that binds foreign
         * code but names no setter itself. */
        cx_push(cg, pre2, cx_text(cg, "#include \"velo/task_stdio.h\"\n"));
    }
    if (!cg->module_mode && entry_args_param(cg, find_main_task(cg)) != NULL) {
        /* `main(args: str)` in PROGRAM mode reads the joined command line from
         * the os_env seam — the same recording `sys.args` reads as a list, so
         * a program cannot see the two disagree. Module mode gets its line from
         * the factory instead and needs no host header. */
        cx_push(cg, pre2, cx_text(cg, "#include \"velo/os_env.h\"\n"));
    }
    if (cg->native_has_async) {
        /* `sleep` parks on a timer; a Domain owner joins children over a
         * nursery, allocating each child with calloc. The async gate excludes
         * strings/dicts, so <stdlib.h> is not GUARANTEED already pulled in
         * for them — but `@extern` runtime glue can still have emitted it
         * above for an unrelated reason, so this goes through
         * emit_stdlib_once rather than a second unconditional push. */
        emit_stdlib_once(cg, pre2); /* calloc */
        /* Through emit_sys_include_quoted rather than a bare push: another
         * emission site earlier in this same function can already have
         * written this exact header for an unrelated reason, and without the
         * shared registry this push would duplicate it (`datetime.velo`'s
         * extern/`@native` row naming it is reached transitively via
         * `http.velo`, and the per-`@native`-row `cheader` include loop just
         * above this block consults the same registry). */
        emit_sys_include_quoted(cg, pre2, "velo/timer.h");
        cx_push(cg, pre2, cx_text(cg, "#include \"velo/nursery.h\"\n"));
        if (cg->native_has_placed_spawn) {
            /* A REMOTE-SAFE spawn names velo_cg_place(),
             * the public spelling of the core's placement policy. */
            cx_push(cg, pre2,
                    cx_text(cg, "#include \"velo/lang/cg_engine.h\"\n"));
        }
        if (program_has_domain_session(cg)) {
            emit_sys_include_quoted(cg, pre2, "velo/lang/oslang.h");
        }
        if (program_has_coroutine_extern(cg)) {
            /* `spawn`-of-a-coroutine lowers to velo_module_spawn_v with a
             * velo_module_arg_t vector. */
            cx_push(cg, pre2, cx_text(cg, "#include \"velo/module.h\"\n"));
        }
    }
    if (cg->native_has_futures) {
        /* `spawn` mints a pool-owned result future the child fulfills and
         * `await` reads; a by-ref RESULT is carried in a region the child
         * builds and the owner adopts (tracked in the owner's region pool,
         * freed at terminate). */
        cx_push(cg, pre2, cx_text(cg, "#include \"velo/future.h\"\n"));
        cx_push(cg, pre2,
                cx_text(cg, "#include \"velo/lang/future_pool.h\"\n"));
        cx_push(cg, pre2,
                cx_text(cg, "#include \"velo/lang/region_pool.h\"\n"));
    }
    if (cg->native_has_reqchan) {
        /* Request channels: the call cell and the per-task
         * ask/owed-reply state; an ask parks on, and a reply fulfils, a
         * reply future. */
        if (!cg->native_has_futures) {
            cx_push(cg, pre2, cx_text(cg, "#include \"velo/future.h\"\n"));
        }
        cx_push(cg, pre2, cx_text(cg, "#include \"velo/lang/reqchan.h\"\n"));
    }
    if (cg->native_has_domain_deadline) {
        /* `with Domain(<deadline>)`: the tightest-enclosing budget and the
         * expiry cancel-set. */
        cx_push(cg, pre2, cx_text(cg, "#include \"velo/lang/cgdomain.h\"\n"));
    }
    if (!cg->native_has_futures &&
        (cg->native_has_byref_chan || cg->native_has_frame_borrow)) {
        /* A by-ref channel RECEIVER tracks each adopted region in the same
         * pool, futures or not; so does the owner a frame-borrowing child
         * adopts into (velo_async_needs_regions). */
        cx_push(cg, pre2,
                cx_text(cg, "#include \"velo/lang/region_pool.h\"\n"));
    }
    if (cg->native_has_futures || cg->native_has_arg_regions ||
        cg->native_has_byref_chan) {
        /* The region primitive carries a by-reference value across a task
         * boundary: an await/select RESULT (child builds, owner adopts — needs
         * futures) OR a spawn ARG SNAPSHOT (owner builds at the spawn call,
         * child adopts — can occur for a bare spawn with no future, hence the
         * widened gate; the arg side uses per-param region fields, not the
         * pool). */
        cx_push(cg, pre2, cx_text(cg, "#include \"velo/region.h\"\n"));
    }
    if (program_has_handle_moves(cg)) {
        cx_push(cg, pre2,
                cx_text(cg, "#include \"velo/lang/handle_move.h\"\n"));
    }
    if ((cg->native_has_pipe || cg_has_file_sites(cg)) &&
        !cg->native_has_sockets) {
        cx_push(cg, pre2, cx_text(cg, "#include \"velo/io.h\"\n"));
    }
    if (cg_has_file_sites(cg)) {
        /* An offload row's park slot (emit_async_offload_park). */
        cx_push(cg, pre2, cx_text(cg, "#include \"velo/lang/cgoffload.h\"\n"));
    }
    if (cg->native_has_sockets) {
        /* listen/connect/accept/sock_recv/sock_send over the IPC transport;
         * accept/sock_recv park on the fd via VELO_TASK_IO_WAIT. io.h is for
         * the state machine's park; cgsock.h holds the fixed socket glue
         * (which pulls ipc.h + socket.h itself). */
        cx_push(cg, pre2, cx_text(cg, "#include \"velo/io.h\"\n"));
        cx_push(cg, pre2, cx_text(cg, "#include \"velo/lang/cgsock.h\"\n"));
    }
    if (cg->native_has_channels) {
        /* Chan()/send/recv over the core channel; recv parks on the channel's
         * wake future. send/recv trade in raw int64 slots — no boxing. */
        if (!cg->native_has_futures) {
            cx_push(cg, pre2,
                    cx_text(cg, "#include \"velo/future.h\"\n")); /* recv
                                                                   * park */
        }
        cx_push(cg, pre2, cx_text(cg, "#include \"velo/chan.h\"\n"));
        if (cg->native_has_byref_chan || cg->native_has_emit) {
            /* A by-reference element rides a {region, value} envelope whose
             * pointer is the raw slot; cgchan.h holds that layout and the
             * undelivered-slot destructor — and the Emit host/envelope
             * helpers (velo_cgrt_emit_*), which the emit globals below
             * reference (velo_chan_host_t reaches the emitted C only
             * through this include). */
            cx_push(cg, pre2, cx_text(cg, "#include \"velo/lang/cgchan.h\"\n"));
        }
    }
    if (cg->native_has_shared) {
        /* shared Dict / shared Set: thin calls into shared_coll.h, the
         * handle held by velo__chans (native_has_channels is set too). */
        cx_push(cg, pre2, cx_text(cg, "#include \"velo/lang/cgshared.h\"\n"));
    }
    if (cg->native_has_served) {
        /* served Dict: requests to its owner task (served.h), the handle
         * held by velo__chans (native_has_channels is set too). */
        cx_push(cg, pre2, cx_text(cg, "#include \"velo/lang/cgserved.h\"\n"));
    }
    /* main is messaging-tier only when it is itself a Domain owner: the host
     * driver then inits its messaging header and passes the base to the engine.
     * (A program can be async — a spawned/owner helper — while main stays a
     * plain task, e.g. reflection reading a Domain task's metadata.) */
    if (cg->lib_mode) {
        /* A LIBRARY has no `main`, so the three VELO_CG_MAIN_* macros — which
         * exist for the host driver alone (its result print, its header tier,
         * its fault read) — describe nothing and are not emitted. What a
         * library unit needs instead is the embedding surface: the fault
         * out-parameter type, and its own generated header, so a wrapper
         * DEFINITION that disagrees with the DECLARATION the host compiles
         * against is a compile error here rather than a miscall there. */
        cx_push(cg, pre2, cx_text(cg, "#include \"velo/lang/cgexport.h\"\n"));
        cx_push(cg, pre2,
                cx_textf(cg, "#include \"%s\"\n\n", cg->lib_hdr_name));
    } else {
        if (cg->module_mode) {
            /* The manifest and the factory typedef. Emitted INSIDE the
             * non-library arm, before the VELO_CG_MAIN_* macros, because a
             * module unit is mostly `--emit-c`'s unit plus a tail, and it keeps
             * those macros (they cost nothing and describe the same entry
             * task).
             *
             * "PLUS A TAIL" IS NOT A BYTE-DIFF PROPERTY: an arena-using module
             * unit is emitted FALLIBLE even when its source contains no
             * fallible operation (see the native_has_fallible assignment), so
             * its body carries statement guards `--emit-c`'s does not, and it
             * emits no fault-site table where `--emit-c` emits one. The two
             * modes still lower the same PROGRAM; they do not produce the same
             * bytes for every program. */
            cx_push(cg, pre2,
                    cx_text(cg, "#include \"velo/lang/cgmodule.h\"\n"));
            /* The FACTORY calls calloc, and it is the module tail's own need —
             * not the program's. Every other emitted calloc rides a feature
             * that pulls <stdlib.h> for itself (strings, dicts, async), so a
             * module whose program uses none of them emitted an undeclared
             * `calloc`: legal C89, an ERROR under the parity flags'
             * -Werror=implicit-function-declaration, and invisible until two
             * such units were compiled with them (H2). Through
             * emit_stdlib_once rather than a bare push: a module whose
             * program DOES also use one of those features would otherwise
             * emit the line twice. */
            emit_stdlib_once(cg, pre2); /* calloc */
        }
        cx_push(cg, pre2,
                cx_textf(cg, "#define VELO_CG_MAIN_MESSAGING %d\n",
                         main_is_owner ? 1 : 0));
        /* Only when set: a checked-in unit stays byte-identical otherwise. */
        if (velo_lang_meta_program_spawns(cg->prog)) {
            cx_push(cg, pre2,
                    cx_text(cg, "#define VELO_CG_MAIN_SUBPROCESS 1\n"));
        }
        cx_push(cg, pre2,
                cx_textf(cg, "#define VELO_CG_MAIN_FALLIBLE %d\n",
                         cg->native_has_fallible ? 1 : 0));
        /* main's OWN return type is `T ! E`, distinct from
         * VELO_CG_MAIN_FALLIBLE above (whether the PROGRAM has any fallible
         * operation at all): the driver reads `velo__result.velo__is_err` /
         * `.velo__ok` instead of treating velo__result as a bare scalar, and
         * (on the error half) `velo__err_msg` — rendered at velo__terminate,
         * see emit_main_error_render — instead of VELO_CG_MAIN_KIND's plain
         * render. */
        cx_push(cg, pre2,
                cx_textf(cg, "#define VELO_CG_MAIN_ERRUNION %d\n",
                         main_is_errunion ? 1 : 0));
        if (main_is_errunion) {
            /* The error line's OPAQUE form, `#<TypeName>`: what
             * the driver prints when the rendered line never arrived (the
             * render ran out of memory and left velo__err_msg NULL) -- the
             * VM's own fallback in lang_vm_render_main_error. A struct's shown
             * name (a generic clone's `Box[Dict[str, int]]`, a mock's
             * `Mock[m.P]`) is identifiers and `[ ] , .` with no quote or
             * backslash, so it needs no escaping. A multi-error union's
             * variant is a runtime fact, so its fallback is the bare
             * `#error`. */
            const struct velo_lang_type *ert =
                tsubst_resolve(task_ret_type(find_main_task(cg)));
            const velo_ast_node_t *esd = ert != NULL ? ert->sdecl : NULL;
            uint32_t elen = 5;
            const char *enm = "error";
            if (esd != NULL && esd->kind == VELO_AST_STRUCT_DECL) {
                enm = velo_ast_struct_shown_name(esd, &elen);
            }
            cx_push(cg, pre2,
                    cx_textf(cg,
                             "#define VELO_CG_MAIN_ERROR_OPAQUE \"#%.*s\"\n",
                             (int)elen, enm));
        }
        cx_push(cg, pre2,
                cx_textf(cg, "#define VELO_CG_MAIN_KIND '%c'\n\n", kind));
    }

    /* The scalar/container/file/socket helpers are static inlines in the
     * velo/lang/cg*.h headers included above, not emitted here. */
    if (cg->native_has_protocols || cg->native_has_any ||
        cg->native_has_errunions) {
        /* A protocol / any value: a runtime tag (the receiver struct's
         * declaration index) + the struct pointer. A method call on a protocol
         * switches on the tag; a match on an `any` dispatches its struct
         * patterns on it. */
        cx_push(cg, pre2,
                cx_text(cg,
                        "typedef struct velo_cgproto {\n"
                        "    int32_t velo__tag;\n"
                        "    void *velo__obj;\n"
                        "} velo_cgproto;\n"
                        /* A None sum/protocol. obj == NULL IS the None test
                         * (struct_index starts at 0, so no tag value can be);
                         * the tag is a value struct_index never returns, so a
                         * match arm's `tag == <index>` never fires on a None
                         * and the method dispatch's switch lands on default. */
                        "#define VELO_CGPROTO_NONE_TAG (-1)\n"
                        /* A child's result its copy refused (DEC-ND-6):
                         * obj is the refusal note, which the await raises. */
                        "#define VELO_CGPROTO_REFUSED_TAG (-2)\n\n"));
        /* A sum/protocol element riding a container's 64-bit slot (LG-S2):
         * ct_slot_cell's arms mint one of these per STORE (an arena copy of
         * the by-value pair, immutable — DEC-LG-6) and deref it on every
         * READ. `-Wno-error=unused-function` (codegen_parity.cflags) already
         * covers a program that has a sum/protocol but no container of one;
         * a library or module unit drops the unused ones (cx_gc_begin). */
        cx_push(cg, pre2, cx_gc_begin(cg));
        cx_push(cg, pre2,
                cx_text(cg,
                        "static inline velo_cgproto *\n"
                        "velo_cgproto_cell(velo_arena_t *velo__arena, "
                        "velo_cgproto velo__v)\n"
                        "{\n"
                        "    velo_cgproto *velo__c = velo_cgalloc(velo__arena, "
                        "sizeof *velo__c);\n"
                        "    if (velo__c != NULL) { *velo__c = velo__v; }\n"
                        "    return velo__c; /* NULL only after an OOM latch "
                        "*/\n"
                        "}\n"
                        /* A stored cell pointer is never 0 (a real arena
                         * address); the ONLY way the slot reads back as 0 is
                         * an OOM-latched velo_cgproto_cell (velo_cgalloc's
                         * NULL) or an out-of-range container read that
                         * already latched *velo__err and returned 0 (the
                         * velo_cg_oom_list rule cgobj.h documents) — both
                         * cases are "there is no real value here", so both
                         * read as the None pair rather than dereferencing a
                         * NULL pointer (DEC-LG-7). */
                        "static inline velo_cgproto\n"
                        "velo_cgproto_slot_get(int64_t velo__s)\n"
                        "{\n"
                        "    if (velo__s == 0) {\n"
                        "        return (velo_cgproto){VELO_CGPROTO_NONE_TAG, "
                        "NULL};\n"
                        "    }\n"
                        "    return *(velo_cgproto *)velo__s;\n"
                        "}\n\n"));
        if (program_needs_proto_copy(cg)) {
            /* FORWARD-declared here, DEFINED later (emit_native_sum_copy /
             * emit_native_proto_list_dup, after every struct copy) —
             * LG-S6/DEC-LG-8, threaded JL-S3. velo_cgproto_
             * copy__rec's tag-dispatch calls each variant/implementor's own
             * velo_cguser_<S>___I___copy[___I___rec], so its DEFINITION must
             * follow every struct copy; velo_cglist_proto_dup__rec calls
             * velo_cgproto_copy__rec. But a boundary-copyable struct with a
             * bare or List-of-cgproto FIELD needs velo_cgproto_copy__rec /
             * velo_cglist_proto_dup__rec inside ITS OWN copy fn — emitted in
             * that same earlier struct-copies pass — so all four (the two
             * public wrappers every existing caller keeps calling, plus the
             * two __rec workers the struct-field arms and each other call)
             * need a declaration here, same as a graph-node struct's __rec
             * worker is forward-declared before its body. */
            cx_push(cg, pre2,
                    cx_text(cg,
                            "static velo_cgproto velo_cgproto_copy("
                            "velo_arena_t *velo__arena, "
                            "velo_cgproto velo__self);\n"
                            "static velo_cgproto velo_cgproto_copy__rec("
                            "velo_arena_t *velo__arena, velo_cgproto "
                            "velo__self, velo_cgdict_ii *velo__seen);\n"
                            "static velo_list_i64 *velo_cglist_proto_dup("
                            "velo_arena_t *velo__arena, "
                            "const velo_list_i64 *velo__s);\n"
                            "static velo_list_i64 "
                            "*velo_cglist_proto_dup__rec(velo_arena_t "
                            "*velo__arena, const velo_list_i64 *velo__s, "
                            "velo_cgdict_ii *velo__seen);\n"
                            "static velo_cgdict *velo_cgdict_si_proto_dup("
                            "velo_arena_t *velo__arena, "
                            "const velo_cgdict *velo__s);\n"
                            "static velo_cgdict "
                            "*velo_cgdict_si_proto_dup__rec(velo_arena_t "
                            "*velo__arena, const velo_cgdict *velo__s, "
                            "velo_cgdict_ii *velo__seen);\n"
                            "static velo_cgdict_ii "
                            "*velo_cgdict_ii_proto_dup(velo_arena_t "
                            "*velo__arena, const velo_cgdict_ii *velo__s);\n"
                            "static velo_cgdict_ii "
                            "*velo_cgdict_ii_proto_dup__rec(velo_arena_t "
                            "*velo__arena, const velo_cgdict_ii *velo__s, "
                            "velo_cgdict_ii *velo__seen);\n\n"));
        }
        if (program_has_sum_ident_eq(cg)) {
            /* Same-sum `==` of a sum with no variant `__eq__` (or a
             * protocol `==`) is REFERENCE IDENTITY: the exact {tag, obj}
             * pair compare, taking the 16-byte values once (single
             * evaluation). */
            cx_push(cg, pre2,
                    cx_text(cg, "static bool\n"
                                "velo_cgproto_ident_eq(velo_cgproto velo__a, "
                                "velo_cgproto velo__b)\n{\n"
                                "    /* obj first: a WIDENED None keeps its "
                                "variant's real tag, so two Nones\n"
                                "     * may carry different tags — obj is the "
                                "test, never the tag. */\n"
                                "    return velo__a.velo__obj == "
                                "velo__b.velo__obj &&\n"
                                "           (velo__a.velo__obj == (void *)0 "
                                "||\n"
                                "            velo__a.velo__tag == "
                                "velo__b.velo__tag);\n}\n\n"));
        }
        cx_push(cg, pre2, cx_gc_end(cg));
    }
    cx_write(cg, pre2);

    /* The declarations that lower to NO C of their own — a `type` sum (a value
     * is a {tag, obj} pair), a `const` (folded into each use) — still carry
     * what their author wrote about them, and this is the only place it can
     * land: the head of the type section, where a reader of the C looks for a
     * type. Each is headed by a line naming the declaration
     * (emit_decl_doc_label) with the declaration it belongs to, since what
     * follows it here is unrelated. */
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_SUM_DECL) {
            emit_decl_doc_label(cg, d, "type",
                                "a compile-time type: no C declaration");
        } else if (d->kind == VELO_AST_REFINE_DECL) {
            emit_decl_doc_label(cg, d, "type",
                                "an erased newtype: no C declaration");
        } else if (d->kind == VELO_AST_CONST_DECL) {
            emit_decl_doc_label(cg, d, "const",
                                "a compile-time value, folded into each use");
        }
    }
    /* Enum type definitions first (their constants are used everywhere). */
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        if (cg->prog->items.items[i]->kind == VELO_AST_ENUM_DECL) {
            emit_native_enum_def(cg, cg->prog->items.items[i]->mod_id,
                                 cg->prog->items.items[i]);
        }
    }
    /* The per-shape tuple typedefs BEFORE the struct defs — a struct FIELD
     * may hold a shape BY VALUE, which needs the complete typedef; a shape's
     * positions reference no struct, so this order dangles nothing. */
    /* A function value is a POINTER to its record: the
     * records' forward names come first, so a tuple position (below) and a
     * struct field may name one before its signature's typedefs exist. */
    /* One helper-GC span through emit_fn_typedefs: a function type's and a
     * tuple shape's helpers are written for every registered shape, and a
     * library or module unit keeps only the called ones. */
    cg_gc_begin(cg);
    emit_fn_forward_typedefs(cg);
    emit_native_optional_typedefs(cg);
    emit_native_tuple_typedefs(cg);
    if (cg->failed) {
        return;
    }
    /* The typed function-value ABI: one `velo_cgfn_<m>`
     * typedef, `velo_cgclosure_<m>` record header and `velo_cgcall_<m>`
     * helper per registered signature, after the enums and tuple typedefs
     * its positions may hold by value. */
    emit_fn_typedefs(cg);
    cg_gc_end(cg);
    if (cg->failed) {
        return;
    }
    /* the nested-container (List[List[T]], Dict[K,List[T]], ...)
     * equality helpers, AFTER the tuple typedefs — a nested shape whose leaf
     * is a tuple calls that tuple's `_eq`/`_list_eq`/`_dict_eq`/`_dict_ii_eq`,
     * which must already be DEFINED (not merely declared) by the time this
     * runs. */
    cg_gc_begin(cg);
    emit_native_nested_container_eq(cg);
    cg_gc_end(cg);
    if (cg->failed) {
        return;
    }
    /* Error-union typedefs (docs/lang/error-model.md): one BY-VALUE struct
     * per distinct emitted TYPEDEF NAME (tasks + struct methods + the
     * fallible builtins), BEFORE the struct defs: a field may hold one by
     * value, and an ok-half struct is a pointer to a tag. Flat, not a C union —
     * ISO-clean; the error half is the cgproto pair the sum machinery
     * dispatches on. */
    /* A fallible BUILTIN's union (`File ! IoError`, `Socket ! IoError`)
     * can appear ONLY at call sites (a match subject in main) — no task
     * returns it — so the decl-return scan below would miss its typedef.
     * Find one call's recorded type per family up front; they also trigger
     * the wrapper emission after the typedefs. */
    const struct velo_lang_type *builtin_eus[EU_FAM_COUNT];
    bool any_builtin_eu = false;
    for (int fam = 0; fam < EU_FAM_COUNT; fam++) {
        builtin_eus[fam] =
            program_builtin_eu_type(cg, (enum builtin_eu_family)fam);
        any_builtin_eu = any_builtin_eu || builtin_eus[fam] != NULL;
    }
    const struct velo_lang_type *open_eu = builtin_eus[EU_FAM_OPEN];
    const struct velo_lang_type *sock_eu = builtin_eus[EU_FAM_SOCKET];
    /* native_has_errunions already accounts for every family — program_
     * has_errunions runs the same scans up front, BEFORE the velo_cgproto
     * typedef gate above (setting the flag this late could not feed that
     * gate; it once read as though it could). */
    assert(!any_builtin_eu || cg->native_has_errunions);
    if (cg->native_has_errunions) {
        /* THE DEDUP KEY IS THE EMITTED NAME, NOT THE VELO TYPE, and the two
         * are not the same relation: emit_eu_cname's ok half goes through the
         * TOKEN table, which ERASES everything the C representation erases.
         * `int` and `char` are both `i64`; every slot-storable `List[X]` is
         * `list`. Two DISTINCT velo unions therefore share one typedef name,
         * and keying the dedup on velo_lang_type_eq emitted that name TWICE —
         * `error: conflicting types for 'velo_cgeu_i64_Bad_0'`, uncompilable
         * C out of an `--emit-c` that exits 0.
         *
         * A program with `-> int ! Bad` beside `-> char ! Bad` would
         * emit the typedef twice, and a CT_LIST_I64 ok half widens the
         * collision to EVERY pair of list element
         * types — two fallible generators yielding different element types
         * is an ordinary program, not a curiosity.
         *
         * Deduping by name is not merely safe but EXACT: the token also
         * decides the typedef's BODY (`i64` -> int64_t, `list` ->
         * velo_list_i64 *), and the nominal arms (enum/struct) put their own
         * instantiation-qualified C name in the token, so same name implies
         * byte-identical typedef. Those two arms are the ones compared by
         * TYPE below; every other arm is decided by its ctype alone. */
        /* Grown on demand: every `@derive[json]` type alone mints two
         * fallible tasks, so no fixed bound fits a real program. */
        eu_typedef_set_t set = {NULL, 0, 0};
        for (size_t bi = 0; bi < EU_FAM_COUNT; bi++) {
            /* One membership rule for every source of a union: the four
             * families cannot collide with each other (file/socket/i64/f64
             * are four tokens), so the name test fires on nothing here
             * today -- it is shared so a fifth family cannot arrive under a
             * laxer one. */
            if (builtin_eus[bi] != NULL &&
                !eu_typedef_once(cg, &set, 0, builtin_eus[bi])) {
                cg_fail(cg, NULL, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
                free((void *)set.seen);
                return;
            }
        }
        for (size_t i = 0; i < cg->prog->items.count && !cg->failed; i++) {
            const velo_ast_node_t *d = cg->prog->items.items[i];
            const velo_ast_node_t *fns1[1] = {d};
            const velo_ast_node_t *const *fns = fns1;
            size_t nfns = 1;
            if ((d->kind == VELO_AST_STRUCT_DECL ||
                 d->kind == VELO_AST_ENUM_DECL) &&
                d->b != NULL) {
                fns = (const velo_ast_node_t *const *)d->b->items.items;
                nfns = d->b->items.count;
            } else if (d->kind != VELO_AST_TASK_DECL) {
                continue;
            }
            for (size_t fi = 0;
                 d->kind == VELO_AST_STRUCT_DECL && fi < d->items.count; fi++) {
                const velo_ast_node_t *fa = d->items.items[fi]->a;
                if (fa != NULL &&
                    !eu_nested_typedefs(cg, &set, d->mod_id, fa->rtype, 0)) {
                    cg_fail(cg, d, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
                    free((void *)set.seen);
                    return;
                }
            }
            for (size_t f = 0; f < nfns && !cg->failed; f++) {
                const velo_ast_node_t *fn = fns[f];
                const struct velo_lang_type *frt = task_ret_type(fn);
                bool ok = frt == NULL || frt->kind != VELO_LT_ERRUNION ||
                          eu_typedef_once(cg, &set, fn->mod_id, frt);
                /* An `await h ! TaskFault` binds a union no declaration
                 * returns. */
                eu_view_scan_t vs = {cg, &set, fn->mod_id, false};
                if (ok && fn->b != NULL) {
                    (void)velo_ast_visit(fn->b, eu_view_typedef_visit, &vs);
                }
                if (ok && !vs.oom) {
                    (void)velo_ast_visit(fn, eu_nested_visit, &vs);
                }
                if (!ok || vs.oom) {
                    cg_fail(cg, fn, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
                    free((void *)set.seen);
                    return;
                }
            }
        }
        free((void *)set.seen);
    }
    /* Struct definitions next (a struct-typed field / param is a pointer to a
     * possibly-later struct — fine, but the tag must exist), then their
     * constructors. Constructors do not call each other, so no forward decls.
     */
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL && !decl_is_extern(d) &&
            !struct_emits_nothing(cg, d)) {
            emit_native_struct_def(cg, d->mod_id,
                                   d); /* an opaque handle emits no typedef */
        }
    }
    emit_size_pins(cg);
    emit_extern_handle_pins(cg);
    if (cg->native_has_emit) {
        /* The Emit host globals + the lazy boot (GI 7a): one host per
         * run, minted on the FIRST registration call's scheduler —
         * exactly the VM's emit-ctx semantics. The fini lines at main's
         * terminate mirror velo_lang_emit_ctx_fini's ordering. */
        cx_node_t *eh = cx_seq(cg);
        cx_push(cg, eh,
                cx_text(cg, "static velo_chan_host_t *velo__emit_host;\n"
                            "static int velo__emit_host_id;\n"
                            "static void *velo__emit_envs;\n"
                            "static int\nvelo__emit_ensure(void)\n{\n"
                            "    if (velo__emit_host == NULL) {\n"
                            "        velo__emit_host = "
                            "velo_cgrt_emit_boot(&velo__emit_host_id);\n"
                            "    }\n"
                            "    return velo__emit_host_id;\n"
                            "}\n\n"));
        cx_write(cg, eh);
    }
    cg_gc_begin(cg); /* a constructor nothing calls is dropped */
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL && !decl_is_extern(d) &&
            !struct_emits_nothing(cg, d)) {
            emit_native_ctor(cg, d->mod_id,
                             d); /* an opaque handle has no constructor */
        }
    }
    cg_gc_end(cg);
    if (cg->native_has_errunions) {
        if (open_eu != NULL) {
            emit_open_eu_wrapper(cg, open_eu);
        }
        if (sock_eu != NULL) {
            emit_sock_eu_wrappers(cg, sock_eu);
        }
        if (builtin_eus[EU_FAM_INT] != NULL) {
            emit_conv_eu_wrapper(cg, builtin_eus[EU_FAM_INT], /*isint=*/true);
        }
        if (builtin_eus[EU_FAM_FLOAT] != NULL) {
            emit_conv_eu_wrapper(cg, builtin_eus[EU_FAM_FLOAT],
                                 /*isint=*/false);
        }
        if (builtin_eus[EU_FAM_DECODE] != NULL) {
            emit_decode_eu_wrapper(cg, builtin_eus[EU_FAM_DECODE]);
        }
        if (builtin_eus[EU_FAM_CHARS] != NULL) {
            emit_chars_eu_wrapper(cg, builtin_eus[EU_FAM_CHARS]);
        }
        if (builtin_eus[EU_FAM_SOCK_READ] != NULL) {
            emit_sock_read_eu_wrapper(cg, builtin_eus[EU_FAM_SOCK_READ]);
        }
        if (builtin_eus[EU_FAM_READ_INTO] != NULL) {
            emit_read_into_eu_wrapper(cg, builtin_eus[EU_FAM_READ_INTO]);
        }
    }
    /* Forward-declare every graph-node struct's __rec worker AND each used
     * container-of-struct copy helper before any body, so mutually-recursive
     * workers (A <-> B, a List[Tree] copy <-> Tree__rec) can call each other.
     */
    static const cg_ctype_t container_kinds[4] = {CT_LIST_I64, CT_SET_STRUCT,
                                                  CT_DICT_SI, CT_DICT_II};
    /* Every copy, keyed, sum-copy, minted-copy and move helper below is in
     * one helper-GC span (through emit_native_proto_shallow): written for
     * every type that could need it, dropped from a library or module unit
     * when nothing calls it. */
    cg_gc_begin(cg);
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        const struct velo_lang_type *insts[VELO_CG_MAX_INSTS];
        int count = struct_copy_emitted_insts(cg, d, insts);
        /* One __rec forward decl per instantiation that is a GRAPH node —
         * judged PER INST (struct_is_graph_node_inst), since a generic's
         * graph-ness varies by instantiation (Box[int] flat vs Box[Point] a
         * graph); the copy-body loop below binds the same g_tsubst and emits
         * the matching per-inst __rec workers. A flat generic can still be a
         * graph node by being a ref target (Box[int] as another struct's
         * field). */
        bool any_graph = false;
        for (int k = 0; k < count; k++) {
            if (struct_is_graph_node_inst(cg, d, insts[k])) {
                emit_native_struct_copy_rec_proto(cg, d->mod_id, d, insts[k]);
                any_graph = true;
            }
        }
        /* A generic element has no `<pfx><S>__rec`: the copy generator's
         * helper names its instantiation's `__rec` directly. */
        if (any_graph && !struct_decl_is_generic(d) &&
            struct_decl_boundary_copyable(cg, d)) {
            for (int k = 0; k < 4; k++) {
                if (struct_needs_container_copy(cg, d, container_kinds[k])) {
                    emit_native_container_copy_proto(cg, d->mod_id, d,
                                                     container_kinds[k]);
                }
            }
        }
    }
    /* A boundary deep-copy per boundary-copyable struct, plus each used
     * container-of-struct copy helper, so a struct / bare List/Dict of structs
     * can be privatised into a spawned child's arena / copied into an owner's
     * arena on await. After the ctors so the struct type exists. */
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        const struct velo_lang_type *cinsts[VELO_CG_MAX_INSTS];
        int ccount = struct_copy_emitted_insts(cg, d, cinsts);
        if (ccount == 0) {
            continue;
        }
        emit_native_struct_copy(cg, d->mod_id, d);
        bool any_graph = false;
        for (int k = 0; k < ccount; k++) {
            any_graph =
                any_graph || struct_is_graph_node_inst(cg, d, cinsts[k]);
        }
        /* A container-of-struct helper is named by the DECL, so only a
         * non-generic struct copyable as a whole has one. */
        if (any_graph && !struct_decl_is_generic(d) &&
            struct_decl_boundary_copyable(cg, d)) {
            for (int k = 0; k < 4; k++) {
                if (struct_needs_container_copy(cg, d, container_kinds[k])) {
                    emit_native_container_copy_one(cg, d->mod_id, d,
                                                   container_kinds[k]);
                }
            }
        }
    }
    /* The per-struct keyed helpers, for each struct used as a Set element
     * and/or a Dict key: its keyed-ops trampolines once, then the set and/or
     * dict helper family -- after the struct types + their forward-declared
     * dunders, before the task bodies that build/query a keyed container. */
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind != VELO_AST_STRUCT_DECL || decl_is_extern(d)) {
            continue;
        }
        bool keyed_set = program_uses_struct_set_of(cg, d);
        bool keyed_dict = program_uses_struct_dict_of(cg, d);
        if (keyed_set || keyed_dict) {
            emit_native_struct_keyed_ops(cg, d);
        }
        if (keyed_set) {
            emit_native_struct_set_helpers(cg, d);
        }
        if (keyed_dict) {
            emit_native_struct_dict_helpers(cg, d);
        }
    }
    emit_native_composite_keyed_helpers(cg);
    /* The sum boundary deep-copy — a tag-dispatch over the struct copies above,
     * so it comes after them. Only when a sum actually crosses a spawn. */
    if (program_needs_proto_copy(cg)) {
        emit_native_sum_copy(cg);
        /* Depends on velo_cgproto_copy just emitted above — LG-S6/DEC-LG-8. */
        emit_native_proto_list_dup(cg);
    }
    /* the minted copy generator's program-level helpers
     * (velo_cgdc_<token>: `.deepcopy()` receivers, and crossing containers no
     * flat dup copies). AFTER the struct and container-of-struct copies,
     * which a shape holding a container of structs names; a tuple position
     * or a capture emits its own leaf-only ones on demand, earlier
     * (`#ifndef`-guarded, so a shape both name is defined once). */
    emit_copy_helpers(cg);
    if (cg->failed) {
        return;
    }
    /* A struct's handle move, after every copy its other fields name. */
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL &&
            struct_decl_moves_handles(cg, d)) {
            emit_native_struct_move_proto(cg, d->mod_id, d);
        }
    }
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL &&
            struct_decl_moves_handles(cg, d)) {
            emit_native_struct_move(cg, d->mod_id, d);
        }
    }
    /* The shallow tag-dispatch `x.copy()` of a sum / protocol reads; needs the
     * struct types only, so it can follow the copies above. */
    if (program_needs_proto_shallow(cg)) {
        emit_native_proto_shallow(cg);
    }
    cg_gc_end(cg);

    /* Marshalling wrappers for @extern functions that take a native struct by
     * pointer — after the struct types they name, before the task bodies that
     * call them. */
    emit_extern_layout_asserts(cg); /* the VM's modelled layout, checked */
    emit_extern_wrappers(cg);
    emit_extern_strdup_helper(cg);
    emit_extern_nrt_wrappers(cg);
    emit_extern_cpx_wrappers(cg);

    /* Forward-declare the helper functions + struct methods (main is a task,
     * never called). */
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (decl_is_extern(d)) {
            continue; /* the C prototype comes from the @extern header */
        }
        /* task_reachable is part of THIS arm's condition, not an early
         * `continue`: the plain-fn arm below is a separate `if`, so a
         * `continue` here would skip it too — and then a sync task spawned only
         * by an UNREACHABLE task got no definition while the call gate still
         * admitted calls to it. Uncompilable C, which is the exact failure this
         * predicate pair exists to prevent. (Harmless while the two arms were
         * an either/or; introduced the moment they stopped being one.) */
        if (d->kind == VELO_AST_TASK_DECL && task_emits_async_run(cg, d)) {
            /* An async / spawned task lowers to a state-machine run_fn over a
             * persisted task struct. Emit the struct (+ its resume-state enum)
             * up front so a Domain owner can allocate its children, and
             * forward- declare the run_fn so the owner's spawn sites + manifest
             * resolve. A task that never runs (unreachable from main — e.g. a
             * Domain owner used only for reflection) emits nothing: its run_fn
             * would be an unused static function — the reachability term is in
             * this arm's condition above. */
            emit_native_async_struct(cg, d->mod_id, d,
                                     task_is_owner_shape(cg, d->mod_id, d));
            cx_node_t *fd = cx_seq(cg);
            cx_push(cg, fd, cx_text(cg, "static velo_task_status_t "));
            cx_push(cg, fd, lower_async_run_name(cg, d));
            cx_push(cg, fd, cx_text(cg, "(velo_task_header_t *);\n\n"));
            cx_write(cg, fd);
        }
        /* NOT an `else if`: a SPAWNED-but-sync task needs BOTH declarations —
         * the run_fn above (because something spawns it) and the plain
         * signature here (because something also calls it). They were an
         * either/or, which is what made `twice(1)` beside `spawn twice(10)`
         * decline; see task_emits_plain_fn. */
        if (d->kind == VELO_AST_TASK_DECL && !is_entry_task(cg, d) &&
            task_emits_plain_fn(cg, d)) {
            if (task_is_generic(d)) {
                /* A generic ORIGINAL: none reaches codegen
                 * (see task_is_native). */
                continue;
            }
            cx_node_t *fd = cx_seq(cg);
            cx_push(cg, fd,
                    lower_native_signature(cg, d->mod_id, d, NULL, true));
            cx_push(cg, fd, cx_text(cg, ";\n"));
            if (cg_task_ll_dests(cg, d) != 0) {
                /* its `velo_lld_` entry (codegen_task.c's
                 * emit_ll_call_wrapper) */
                cg->sig_lld = true;
                cx_push(cg, fd,
                        lower_native_signature(cg, d->mod_id, d, NULL, true));
                cg->sig_lld = false;
                cx_push(cg, fd, cx_text(cg, ";\n"));
            }
            if (cg_task_is_par_chunk(d)) {
                /* its `velo_par_` entry (codegen_par.c) */
                cg->sig_par = true;
                cx_push(cg, fd,
                        lower_native_signature(cg, d->mod_id, d, NULL, true));
                cg->sig_par = false;
                cx_push(cg, fd, cx_text(cg, ";\n"));
            }
            cx_write(cg, fd);
        } else if (d->kind == VELO_AST_STRUCT_DECL && d->b != NULL &&
                   !struct_emits_nothing(cg, d)) {
            /* Emitted from INSIDE this arm, never from a new sibling arm
             * before it: an earlier `else if` on STRUCT_DECL CONSUMES the
             * decl and this arm never runs — every sync method then comes
             * out implicitly declared. */
            for (size_t m = 0; m < d->b->items.count; m++) {
                const velo_ast_node_t *md = d->b->items.items[m];
                if (task_needs_async_lowering(cg, md)) {
                    /* An async METHOD is a state machine like any async task:
                     * task struct (+ resume enum) up front, run_fn forward-
                     * declared so call sites resolve. */
                    emit_native_async_struct(
                        cg, d->mod_id, md,
                        task_is_owner_shape(cg, d->mod_id, md));
                    cx_node_t *afd = cx_seq(cg);
                    cx_push(cg, afd, cx_text(cg, "static velo_task_status_t "));
                    cx_push(cg, afd, lower_async_run_name(cg, md));
                    cx_push(cg, afd,
                            cx_text(cg, "(velo_task_header_t *);\n\n"));
                    cx_write(cg, afd);
                }
                /* NOT an `else` — the same rule the task loops state at their
                 * own arms: a method can need BOTH forms. task_is_child_shape
                 * matches spawned names textually, so a SYNC method sharing a
                 * name with a spawned free task classifies child-shaped and
                 * gets a run_fn — while every ordinary call to it still needs
                 * the plain symbol (review-measured as uncompilable C when
                 * these arms were exclusive). task_emits_plain_fn is the one
                 * predicate for the sync half, exactly as at the call sites. */
                if (task_emits_plain_fn(cg, md)) {
                    cx_node_t *fd = cx_seq(cg);
                    cx_push(cg, fd,
                            lower_native_signature(cg, d->mod_id, md, d, true));
                    cx_push(cg, fd, cx_text(cg, ";\n"));
                    if (cg_task_ll_dests(cg, md) != 0) {
                        /* its `velo_lld_` entry, as a task's above */
                        cg->sig_lld = true;
                        cx_push(
                            cg, fd,
                            lower_native_signature(cg, d->mod_id, md, d, true));
                        cg->sig_lld = false;
                        cx_push(cg, fd, cx_text(cg, ";\n"));
                    }
                    cx_write(cg, fd);
                }
                /* A `__str__` that is a state machine only for its reply
                 * also gets the plain symbol every render calls. */
                if (str_render_reply_only(cg, md)) {
                    cx_node_t *fd = cx_seq(cg);
                    cx_push(cg, fd,
                            lower_native_signature(cg, d->mod_id, md, d, true));
                    cx_push(cg, fd, cx_text(cg, ";\n"));
                    cx_write(cg, fd);
                }
            }
        } else if (d->kind == VELO_AST_ENUM_DECL && d->b != NULL &&
                   !struct_emits_nothing(cg, d)) {
            /* An enum method forward-declares exactly like a
             * struct method above — same reasoning, same predicates
             * (task_needs_async_lowering is checker-refused for an enum
             * method today, DEC-68-1 residue, so only the plain-fn half is
             * ever live; kept symmetric anyway rather than assuming that
             * stays true). struct_emits_nothing is reused as-is: it reads
             * only `->c` (always NULL for an enum), so it is trivially
             * false here — an enum never "emits nothing". */
            for (size_t m = 0; m < d->b->items.count; m++) {
                const velo_ast_node_t *md = d->b->items.items[m];
                if (task_needs_async_lowering(cg, md)) {
                    emit_native_async_struct(
                        cg, d->mod_id, md,
                        task_is_owner_shape(cg, d->mod_id, md));
                    cx_node_t *afd = cx_seq(cg);
                    cx_push(cg, afd, cx_text(cg, "static velo_task_status_t "));
                    cx_push(cg, afd, lower_async_run_name(cg, md));
                    cx_push(cg, afd,
                            cx_text(cg, "(velo_task_header_t *);\n\n"));
                    cx_write(cg, afd);
                }
                if (task_emits_plain_fn(cg, md)) {
                    cx_node_t *fd = cx_seq(cg);
                    cx_push(cg, fd,
                            lower_native_signature(cg, d->mod_id, md, d, true));
                    cx_push(cg, fd, cx_text(cg, ";\n"));
                    cx_write(cg, fd);
                }
            }
        }
    }
    /* The fault-site accessor's PROTOTYPE, ahead of every body: an explicit
     * await's failed arm resolves the awaited child's carried site through it
     * (emit_child_fault_print) and a module entry's result through it
     * (emit_module_result_finish), and the table that defines it is emitted
     * after the bodies (emit_fault_site_table, whose linkage this mirrors). */
    if (cg->native_has_fallible && !cg->failed) {
        cx_write(cg,
                 cx_textf(cg,
                          "%sconst velo_cg_site_t *velo_cg_fault_site("
                          "int32_t velo__i);\n",
                          cg->lib_mode || cg->module_mode ? "static " : ""));
    }
    /* The print helper's PROTOTYPE, ahead of every body:
     * each print site calls it; it is defined after the bodies, beside the
     * render descriptors it indexes (emit_render_tables). */
    emit_render_print_decl(cg);
    emit_render_main_error_decl(cg);
    emit_render_str_decl(cg);
    cg_gc_begin(cg); /* dropped with its definition when no site names it */
    emit_long_lit_decl(cg);
    cg_gc_end(cg);
    cx_write(cg, cx_text(cg, "\n"));
    /* Protocol dispatch functions (call the now-declared concrete methods; the
     * task bodies below call these). */
    if (cg->native_has_protocols) {
        cg_gc_begin(cg); /* a thunk no call site names is dropped */
        emit_native_dispatch_helpers(cg);
        cg_gc_end(cg);
    }
    /* Each structural sum's `==` helper: calls the now-declared variant
     * `__eq__`s and is called by the derived trampolines below; `static
     * inline`, so one no site names costs nothing. */
    for (size_t i = 0; i < cg->prog->items.count && !cg->failed; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_SUM_DECL) {
            emit_native_sum_eq(cg, d);
        }
    }
    /* Each @derive'd struct's layout table + trampolines:
     * the trampolines call the now-declared concrete methods and enum name
     * tasks; the method SHELLS below name the table. */
    for (size_t i = 0; i < cg->prog->items.count && !cg->failed; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL && !decl_is_extern(d) &&
            !struct_emits_nothing(cg, d)) {
            emit_native_struct_derived_ops(cg, d);
        }
    }
    /* Closure functions + thunks: call the now-declared user tasks, and are
     * called by the task bodies below (which build the closure values). */
    if (cg->native_has_closures) {
        emit_closure_helpers(cg);
    }
    /* The lazy-generator step machinery: state structs + step functions for
     * every generator some for-in pulls lazily. After the helper forward
     * decls (a step body may call helpers), before the bodies that drive
     * the steps. */
    if (!cg->failed) {
        emit_native_gen_machinery(cg);
    }

    /* Struct AND enum method bodies (before the task bodies that
     * may call them). struct_emits_nothing reads only `->c` (always NULL for
     * an enum), so it is trivially false for one — an enum method's body is
     * always emitted. */
    for (size_t i = 0; i < cg->prog->items.count && !cg->failed; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if ((d->kind == VELO_AST_STRUCT_DECL ||
             d->kind == VELO_AST_ENUM_DECL) &&
            d->b != NULL && !struct_emits_nothing(cg, d)) {
            for (size_t m = 0; m < d->b->items.count && !cg->failed; m++) {
                const velo_ast_node_t *md = d->b->items.items[m];
                if (task_needs_async_lowering(cg, md)) {
                    /* The async RUN body — the sync emitter walking into a
                     * park would segfault the compiler (see struct_is_native's
                     * method loop). */
                    emit_native_async_run(
                        cg, d->mod_id, md,
                        task_is_owner_shape(cg, d->mod_id, md));
                }
                /* NOT an `else` — see the forward-declaration arm: a
                 * child-shaped-but-sync method needs both, and the plain
                 * body is emitted exactly once either way. */
                if (task_emits_plain_fn(cg, md)) {
                    emit_native_task(cg, d->mod_id, md, d);
                }
                if (d->kind == VELO_AST_STRUCT_DECL &&
                    str_render_reply_only(cg, md)) {
                    cg->reply_render = true;
                    emit_native_task(cg, d->mod_id, md, d);
                    cg->reply_render = false;
                }
            }
        }
    }
    for (size_t i = 0; i < cg->prog->items.count && !cg->failed; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind != VELO_AST_TASK_DECL) {
            continue; /* structs already emitted */
        }
        if (decl_is_extern(d)) {
            continue; /* the C definition comes from the @extern header */
        }
        /* Reachability is part of the condition, NOT an early `continue` — see
         * the forward-declaration loop above for what a `continue` here cost.
         */
        if (task_emits_async_run(cg, d)) {
            /* Struct + resume-state enum were emitted with the forward decls;
             * an unreachable one (reflection-only) was skipped there too. */
            emit_native_async_run(cg, d->mod_id, d,
                                  task_is_owner_shape(cg, d->mod_id, d));
        } else if (is_entry_task(cg, d)) {
            emit_native_main_task(cg, d->mod_id, d);
        }
        /* NOT an `else`: mirrors the forward-declaration loop above. A
         * SPAWNED-but-sync task gets its run_fn from the arm above AND its
         * plain body here — the run_fn CALLS this one, so the body is emitted
         * exactly once and the two cannot drift. */
        if (!is_entry_task(cg, d) && task_emits_plain_fn(cg, d)) {
            emit_native_task(cg, d->mod_id, d, NULL);
        }
    }
    emit_fault_site_table(cg);
    emit_render_tables(cg);
    cg_gc_begin(cg);
    emit_long_lit_table(cg);
    cg_gc_end(cg);
    if (cg->lib_mode) {
        emit_export_surface(cg);
    }
    if (cg->module_mode) {
        emit_module_surface(cg);
    }
}

/* A TREE TOO DEEP FOR THE NATIVE GATES AND EMITTERS DECLINES THE PROGRAM.
 * Every walk in this backend loops a flat operator chain's spine (a gate
 * through cg_spine_eval, a scan through velo_ast_visit / velo_ast_walk, the
 * emitter through lower_native_chain_flat), but each still recurses into an
 * operand, ~4.4 KB of C stack a level in Debug and ~11.5 KB under ASan, so
 * the bound is on the depth with a long chain's spine links free
 * (velo_ast_nesting_exceeds; a chain short enough to lower nested costs a
 * level a link). Asked once the scans are built and before the first gate,
 * with an iterative walk, per top-level declaration so the decline trace
 * names the one that is too deep. Returns true after failing @p cg. */
static bool
program_has_unwalkable_depth(cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_IMPORT ||
            !velo_ast_nesting_exceeds(d, VELO_AST_RECURSIVE_DEPTH_MAX,
                                      CG_CHAIN_FLAT_MIN)) {
            continue;
        }
        (void)CG_DECLINE(d, "an expression tree deeper than the native "
                            "backend walks (VELO_AST_RECURSIVE_DEPTH_MAX)");
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "the C backend cannot natively compile this program");
        return true;
    }
    return false;
}

/* Does the program bind an `@extern` of a module outside the standard library?
 * Foreign code can set a stream slot of the running task, so such a program
 * returns a parking callee's table to its caller, as the VM's frames do; the
 * standard library's own externs are known not to. */
static bool
program_binds_user_extern(const cg_t *cg)
{
    const velo_ast_node_t *prog = cg->prog;
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind != VELO_AST_TASK_DECL || !decl_is_extern(d)) {
            continue;
        }
        const char *path =
            d->mod_id < prog->nmod_paths && prog->mod_paths != NULL
                ? prog->mod_paths[d->mod_id]
                : NULL;
        if (path == NULL || path[0] != '<') {
            return true;
        }
    }
    return false;
}

#ifndef NDEBUG
/* THE TWO PARK PREDICATES AGREE, per declaration with a body, on every
 * program that lowers natively: the VM cuts a plain call's fault line by
 * velo_lang_waits_body(NATIVE) as the stand-in for this backend's own ruling,
 * task_is_async_eff. A body-less declaration (an `@extern`) is left out: the
 * closure never marks it, and its callers carry the park through
 * node_is_complex_extern_call. A program the backend declines is never
 * emitted, so a function value that parks only on the VM's side does not
 * count. */
static void
wait_agreement_assert(const cg_t *cg)
{
    velo_lang_waits_t *w = velo_lang_waits_create(cg->prog);
    if (w == NULL || cg->spawn_graph == NULL) {
        velo_lang_waits_destroy(w);
        return;
    }
    for (size_t i = 0; i < cg->spawn_graph->count; i++) {
        const velo_ast_node_t *d = cg->spawn_graph->decls[i];
        if (d->b == NULL) {
            continue;
        }
        bool eff = cg->spawn_graph->async_eff[i] != 0;
        bool waits = velo_lang_waits_body(w, d, VELO_LANG_WAIT_MODE_NATIVE);
        if (eff != waits) {
            velo_text_printf(stderr,
                             "wait agreement: %.*s@%u: task_is_async_eff=%d, "
                             "velo_lang_waits_body(NATIVE)=%d\n",
                             (int)d->text_len, d->text, (unsigned)d->line, eff,
                             waits);
        }
        assert(eff == waits && "task_is_async_eff and waits_body disagree");
    }
    velo_lang_waits_destroy(w);
}
#endif

static void
emit_program(cg_t *cg)
{
    /* Wipe find_task_by_name's memoization cache FIRST, unconditionally —
     * before any gate/emit code can run a single lookup against THIS
     * program. See find_task_by_name's own block comment for why a cache
     * reset (not a lazy pointer-identity check) is what a process that
     * compiles many different programs in sequence needs. */
    cg_ftbn_reset();

    /* Build the closure registry before gating so the native check can resolve
     * a lambda's enclosing task (for its capture types) and index. */
    register_closures(cg);

    /* THE CHAN-CAP LATCH MUST BE SET BEFORE THE SPAWN GRAPH IS BUILT.
     * cg_spawn_graph_build's edge_call scan
     * calls task_is_async_eff on every call target, which reads
     * native_has_chan_cap through node_has_sync_unlowerable_async to decide
     * whether a bare `send` parks. Computed AFTER the graph, a task whose ONLY
     * async construct is a bounded send classified SYNC during the scan (the
     * latch still zero-initialised false), so it gets no call/child edge:
     * unreachable from main, no struct/run_fn emitted. The GATES and the
     * EMITTER, which run once the (by-then-true) latch is set, still judge the
     * same call sync-call-to-async and lower it as a spawn — a call into a task
     * the forward-decl loop skipped. Uncompilable C: `velo_user_sender_task_t`
     * undeclared. node_has_chan_cap / program_any_fn_all read only cg->prog, so
     * hoisting the assignment here changes no ANSWER, only when it is known. */
    cg->native_has_chan_cap = program_any_fn_all(cg, node_has_chan_cap);
    /* The plans' latch (a stdin read beside a spawn included), and any
     * `pipe()` at all. */
    cg->native_has_pipe = program_any_fn_all(cg, node_has_pipe) ||
                          velo_lang_program_pipe_latched(cg->prog);
    cg_nopark_io_build(cg);
    if (cg->failed) {
        return;
    }
    cg->native_has_set_stdio = program_any_fn_all(cg, node_has_set_stdio) ||
                               program_binds_user_extern(cg);
    /* Before the gates: cg_result_keeps_sessions reads it at the E4 cell. */
    cg->native_has_sockets = program_has_sockets(cg);

    /* The recursion plan's guard points, the calls the VM checks its frame
     * budget at (cg_call_needs_depth_guard). */
    if (velo_lang_recursion_plan_create(cg->prog, &cg->recursion) !=
        VELO_SUCCESS) {
        cg_fail(cg, cg->prog, VELO_CG_UNSUPPORTED,
                "out of memory building the recursion plan");
        return;
    }
    if (velo_lang_file_park_sites_stamp(cg->prog, &cg->n_file_sites) !=
        VELO_SUCCESS) {
        cg_fail(cg, cg->prog, VELO_CG_UNSUPPORTED,
                "out of memory building the file park sites");
        return;
    }
    /* Build the spawn graph before ANYTHING queries the child/reachability
     * axes — the gates and the emitters both read it, and the predicates
     * assert it exists rather than silently classifying all-false. */
    cg_spawn_graph_build(cg);
    if (cg->failed) {
        return;
    }
    if (cg->park_hoist) {
        cg->park_hoisted = cg_park_hoist_apply(cg);
        if (cg->park_hoisted || cg->failed) {
            return;
        }
    }
    /* Nothing below rewrites the tree, so every long-lived-region ask from
     * here on reads one table (out of memory: each asks by a visit). */
    if (velo_lang_region_roots_create(cg->prog, &cg->region_roots) ==
        VELO_SUCCESS) {
        velo_lang_region_roots_install(cg->region_roots);
    }
    if (program_has_unwalkable_depth(cg)) {
        return;
    }
    cg_copy_shapes_build(cg);
    if (cg->failed) {
        return;
    }
    /* Before the borrow latches: an owed-table borrower
     * (task_borrows_caller_owed) is a memory borrower. */
    cg->native_has_reqchan = program_any_fn(cg, node_has_reqchan_op);
    cg->native_has_frame_borrow = program_has_frame_borrow(cg);
    cg->native_has_memory_borrow = program_has_memory_borrow(cg);

    /* A compiled program needs a runnable ENTRY — reject a missing `main` with
     * a clear error rather than emitting an entry-less unit (the host driver
     * hardcodes velo_user_main___I___run). This is orthogonal to whether the
     * code lowers natively, so it is checked HERE, not folded into
     * program_is_native (which now answers only "does all the code lower?").
     * main's RETURN TYPE is not gated by the backend at all — the checker
     * (main_return_cannot_escape) already rejects a `main` returning anything
     * but a by-value escapable scalar/char/enum/None, so a bad-return main
     * never reaches codegen. */
    if (cg->lib_mode) {
        /* THE ENTRY RULE INVERTS IN LIBRARY MODE, and it is one rule either
         * way: a compiled unit's entry is declared, not guessed. `--emit-c`
         * needs a `main` because the host driver hardcodes
         * velo_user_main___I___run;
         * `--emit-lib` emits no driver, and a `main` in a library would be a
         * `static` run_fn nothing calls — an unused-function warning the
         * parity flags make fatal, on a task the author meant to run. */
        int nexports = 0;
        for (size_t i = 0; i < cg->prog->items.count; i++) {
            const velo_ast_node_t *d = cg->prog->items.items[i];
            if (d->kind == VELO_AST_TASK_DECL && is_main_task(d)) {
                cg_fail(cg, d, VELO_CG_UNSUPPORTED,
                        "`--emit-lib` compiles a LIBRARY, which has no entry "
                        "point: remove `main` (or compile with `--emit-c`)");
                return;
            }
            if (is_export_task(d)) {
                nexports++;
            }
        }
        if (nexports == 0) {
            /* An empty header is a file that says a library exists and offers
             * nothing — the failure would surface at the host's first call, as
             * an undefined symbol naming a function nobody declared. Named
             * here instead. */
            cg_fail(cg, cg->prog, VELO_CG_UNSUPPORTED,
                    "`--emit-lib` found no `@export` task: mark the tasks a C "
                    "host should be able to call with `@export`");
            return;
        }
        /* `@abi[prefix=<stem>]` — the INTERNAL prefix spelled as the export
         * STEM — makes the internal `<stem>_<task>` and the exported wrapper
         * `<stem>_<task>` one C name (and `struct <stem>_<S>` the internal
         * struct AND its mirror): found live as "conflicting
         * types" and "redefinition of struct" inside GENERATED text. The
         * `init`/`fini` rule's argument applies: every other export refusal
         * is named, so this one is too. user_prefix carries its trailing
         * `_` (resolve_user_prefix), the stem does not. */
        size_t stemlen = strlen(cg->lib_prefix);
        if (strncmp(cg->user_prefix, cg->lib_prefix, stemlen) == 0 &&
            cg->user_prefix[stemlen] == '_' &&
            cg->user_prefix[stemlen + 1] == '\0') {
            cg_fail(cg, cg->prog, VELO_CG_UNSUPPORTED,
                    "`--emit-lib` cannot compile a unit whose internal symbol "
                    "prefix (`@abi[prefix=...]`, default `velo_user`) equals "
                    "the file's stem: the internal symbols and the exported "
                    "`<stem>_<task>` wrappers would share one C name");
            return;
        }
    } else if (find_main_task(cg) == NULL) {
        cg_fail(cg, cg->prog, VELO_CG_UNSUPPORTED,
                "the C backend needs a `main` task to compile");
        return;
    }

    /* native_has_chan_cap is set ABOVE NOW, before the spawn graph build
     * — before program_is_native, which the earlier assignment satisfies a
     * fortiori. The chan-cap latch is read by the GATES (the send arm's
     * IDENT restriction; the state-count ceiling's send term) and by the
     * SPAWN GRAPH's edge_call scan (task_is_async_eff), all of which must
     * see the fully-computed value — UNFILTERED (program_any_fn_all): the
     * emitted-body filter reads task_needs_async_lowering, whose sync/async
     * ruling itself reads THIS flag (node_has_sync_unlowerable_async), so a
     * filtered walk would classify send-only tasks under the flag's
     * pre-assignment value and could answer differently after it. The close
     * latch stays with the emission-only latches below: no gate (and no
     * spawn-graph scan) reads it. */

    /* THE EXPORT GATE RUNS HERE, not with the entry-rule check above, and the
     * order is load-bearing: export_task_ok asks task_emits_plain_fn, whose
     * sync/async ruling reads native_has_chan_cap (a bounded send is a park).
     * Asked one line earlier it would classify a send-only task under that
     * flag's pre-assignment value — the same trap the flag's own comment
     * records for the gates. */
    if (cg->lib_mode) {
        for (size_t i = 0; i < cg->prog->items.count; i++) {
            const velo_ast_node_t *d = cg->prog->items.items[i];
            if (is_export_task(d) && !export_task_ok(cg, d)) {
                return;
            }
        }
    }

    /* THE MODULE GATE RUNS HERE for the same reason the export gate does, one
     * predicate deeper: it asks task_emits_async_run, whose sync/async ruling
     * reads native_has_chan_cap (a bounded send is a park). Asked before that
     * latch is assigned it would classify a send-only `main` as synchronous
     * and emit a factory for a task that parks. */
    if (cg->module_mode && !module_entry_ok(cg)) {
        return;
    }

    if (program_is_native(cg)) {
#ifndef NDEBUG
        wait_agreement_assert(cg);
#endif
        if (cg->scope_trace != NULL) {
            /* The unit the native plan reads (pruned, re-checked, hoisted):
             * the one tree --why-not-rewind has to judge. */
            (void)velo_lang_scope_trace(cg->prog, 0, cg->scope_trace->out);
            cg->scope_trace->done = true;
            return;
        }
        emit_native_program(cg);
        return;
    }

    /* The legacy boxed fallback (which lowered any non-native program onto the
     * tagged velo_lang_value_t runtime) was removed: the C backend is
     * native-only. A program the native path cannot compile is now a clean
     * codegen error — the bytecode VM still runs
     * such programs. */
    cg_fail(cg, cg->prog, VELO_CG_UNSUPPORTED,
            "the C backend cannot natively compile this program");
}

#ifndef NDEBUG
/* DEBUG-ONLY enforcement of the resolved-AST contract (*
 * docs/lang/resolved-ast.md): every Debug build of every program that reaches
 * native emission re-walks the just-checked tree and aborts, with the offending
 * node(s) named, the moment a backend-promised stamp (rtype / resolved_decl / a
 * STRUCT pattern's resolved_decl, ...) is missing -- rather than letting a
 * gate/emitter walk into the gap later and segfault or silently mis-lower (the
 * exact bug shape this contract exists to foreclose). A ctest case
 * (tools/ast_verify_corpus.sh, the `ast_verify_resolved_corpus` case) ALSO
 * sweeps the corpus directly so the check has a dedicated, clearly-named
 * failure outside of whichever other gate happens to hit this path first; this
 * guard is what makes the CHECK ITSELF run on every one of the ~1750
 * test_lang_codegen cases, fuzz_smoke's generated programs, and every
 * parity.sh/parity-asan.sh invocation too, for free, since they all funnel
 * through this one function. Release builds skip it (NDEBUG), matching every
 * other DEBUG-ONLY sanity check in this codebase (vm.c's socket-pool one, e.g.)
 * -- the corpus ctest case is Debug-built, so coverage is unaffected. */
static void
codegen_verify_resolved_or_abort(const velo_ast_node_t *unit)
{
    velo_ast_verify_result_t violations = {0};
    if (velo_ast_verify_resolved(unit, &violations)) {
        return;
    }
    velo_text_printf(stderr,
                     "velo: INTERNAL ERROR: resolved-AST contract violated "
                     "(docs/lang/resolved-ast.md) -- %zu node(s):\n",
                     violations.count);
    for (size_t i = 0; i < violations.count; i++) {
        const velo_ast_verify_violation_t *v = &violations.items[i];
        velo_text_printf(stderr, "  %u:%u: %s\n", v->node->line, v->node->col,
                         v->rule);
    }
    velo_ast_verify_result_destroy(&violations);
    abort();
}
#endif /* NDEBUG */

/* Lower the pruned, checked @p unit. With @p hoisted non-NULL the nested
 * parking-call hoist runs first (codegen_park_hoist.c): when it rewrites the
 * tree nothing has been written yet, *@p hoisted says so, and the caller
 * re-checks and comes back without it. The rewrite is PERMANENT in the
 * caller's tree (velo_lang_codegen_c takes a const program; unlike the prune,
 * nothing restores it). */
static velo_error_code_t
codegen_emit_unit(const velo_ast_node_t *unit, FILE *out, bool lib_mode,
                  FILE *lib_hdr, const char *lib_prefix,
                  const char *lib_hdr_name, const char *module_name,
                  velo_lang_eval_diag_t *diag, bool *hoisted,
                  cg_scope_trace_t *trace)
{
#ifndef NDEBUG
    /* The tree is now exactly what every gate/emitter below will see (the
     * check above has finished folding/monomorphizing/pruning), so this is
     * the one place to catch a missing stamp before anything reads it. */
    codegen_verify_resolved_or_abort(unit);
#endif
    /* The unit's user-symbol prefix, resolved ONCE from the AST — after the
     * type check, because that is what validated the attribute's value (see
     * velo_lang_meta_abi_prefix). The buffer outlives both cg_t initialisers
     * below, which borrow it. */
    char pfxbuf[VELO_MANGLE_USER_PREFIX_MAX + 2];
    velo_error_code_t prc =
        resolve_user_prefix(unit, pfxbuf, sizeof pfxbuf, diag);
    if (prc != VELO_SUCCESS) {
        return prc;
    }
    /* No import is added or removed while the unit is emitted
     * (velo/lang/ast_imports.h; the park hoist rewrites task bodies only). */
    velo_ast_import_index_t *imports = velo_ast_import_scope_begin(unit);
    /* ONE ARM, ONE WRITER: the printer's own output is the deterministic,
     * final text (see cg->indent), so both platforms write straight into
     * @p out, byte-identical on both. A gate decline (the ordinary case)
     * emits nothing, because the gate runs before emit_program; a cg_fail
     * raised mid-emission (unreachable in practice -- the gate exists to make
     * it so) can leave partial C already written. A library or module unit
     * goes through the helper-GC capture first (cg_gc_open) and writes
     * nothing when the emit fails. */
    cg_t cg = {.out = out,
               .prog = unit,
               .diag = diag,
               .user_prefix = pfxbuf,
               .user_prefix_len = strlen(pfxbuf),
               .lib_mode = lib_mode,
               .lib_hdr = lib_hdr,
               .lib_prefix = lib_prefix,
               .lib_hdr_name = lib_hdr_name,
               .park_hoist = hoisted != NULL,
               .scope_trace = trace,
               .module_mode = module_name != NULL,
               .module_name = module_name,
               .trace_gen = cg_trace_gen_requested()};
    velo_arena_init(&cg.cx_arena, 0);
    /* The emit adds and removes no item (the park hoist rewrites bodies). */
    cg.names = cg_names_create(unit);
    /* A library or module unit is captured and its unused helpers dropped
     * before it reaches @p out (codegen_gc.c): a host may build it with
     * -Werror=unused-function. */
    if ((lib_mode || cg.module_mode) && !cg_gc_open(&cg)) {
        cg_fail(&cg, unit, VELO_ERROR_OUT_OF_MEMORY,
                "no scratch stream for the unit's helper GC");
    }
    cg_check_unit_names(&cg, unit);
    cg_collect_extern_syms(&cg, unit);
    /* THE CAPTURE PLAN (capture_plan.h): built here, over the
     * pruned and re-checked unit, before any gate asks for a lambda's
     * captures. Its refusals are this emit's errors at the lambda they name
     * (too many captures -- DEC-567-8, the one cap the VM enforces too; or a
     * lambda the checker never stamped, which cannot happen after the
     * check above and fails closed if it ever does). */
    const velo_ast_node_t *bad = NULL;
    velo_error_code_t caprc =
        velo_lang_capture_plan_create(unit, &cg.capplan, &bad);
    if (caprc != VELO_SUCCESS) {
        char capmsg[96];
        snprintf(capmsg, sizeof capmsg, "%s",
                 caprc == VELO_ERROR_OUT_OF_MEMORY
                     ? "out of memory building the capture plan"
                     : "internal: the capture plan refused a lambda");
        if (caprc == VELO_ERROR_LANG_RUNTIME) {
            snprintf(capmsg, sizeof capmsg,
                     "lambda captures too many variables (the limit is %d)",
                     VELO_LANG_MAX_CAPTURES);
        }
        cg_fail(&cg, bad, caprc, capmsg);
    } else if (!cg.failed) {
        /* THE RECORDED @extern PLAN (extern_plan.h): over
         * the same pruned, re-checked unit, before any gate asks about an
         * `@extern`. A refusal (a struct the checker never resolved) fails
         * closed at the declaration it names. */
        const velo_ast_node_t *xbad = NULL;
        velo_error_code_t xrc =
            velo_lang_extern_plan_create(unit, &cg.extplan, &xbad);
        if (xrc != VELO_SUCCESS) {
            cg_fail(&cg, xbad, xrc,
                    xrc == VELO_ERROR_OUT_OF_MEMORY
                        ? "out of memory building the extern plan"
                        : "internal: the extern plan refused this '@extern' "
                          "declaration");
        } else {
            emit_program(&cg);
        }
    }
    if (!cg_gc_close(&cg, out, !cg.failed) && !cg.failed) {
        cg_fail(&cg, unit, VELO_ERROR_OUT_OF_MEMORY,
                "out of memory in the unit's helper GC");
    }
    velo_lang_extern_plan_destroy(cg.extplan);
    cg.extplan = NULL;
    velo_lang_capture_plan_destroy(cg.capplan);
    cg.capplan = NULL;
    cg_cancel_fini(&cg);
    cg_arg_temps_fini(&cg);
    cg_fault_sites_fini(&cg);
    cg_closure_registry_fini(&cg);
    cg_exit_plans_fini(&cg);
    cg_nopark_io_fini(&cg);
    velo_lang_region_roots_destroy(cg.region_roots);
    cg.region_roots = NULL;
    cg_names_destroy(cg.names);
    cg.names = NULL;
    velo_ast_import_scope_end(imports);
    velo_arena_fini(&cg.cx_arena);
    cg_copy_walk_fini();
    tsubst_deep_fini();
    cg_record_used_tensor_kernel(cg.native_has_tensor_kernel);
    cg_record_used_tls(program_has_tls(&cg));
    if (hoisted != NULL) {
        *hoisted = cg.park_hoisted;
    }
    return cg.failed ? cg.error : VELO_SUCCESS;
}

/* The one body behind velo_lang_codegen_c and velo_lang_codegen_lib: they
 * differ only in the four library fields, and a second copy of the
 * typecheck / memstream / discard-on-decline dance is a copy of the reasoning
 * in the long comment inside it. */
static velo_error_code_t
codegen_emit_untimed(const velo_ast_node_t *program, FILE *out, bool lib_mode,
                     FILE *lib_hdr, const char *lib_prefix,
                     const char *lib_hdr_name, const char *module_name,
                     velo_lang_eval_diag_t *diag, cg_scope_trace_t *trace)
{
    if (diag != NULL) {
        diag->error = VELO_SUCCESS;
        diag->line = 0;
        diag->col = 0;
        diag->msg[0] = '\0';
    }
    /* Type-check with recording, so every expression carries its resolved type
     * (node->rtype) for native emission. Self-sufficient: a type-invalid
     * program is rejected here rather than mis-emitted. The types live until we
     * return. */
    velo_lang_typeinfo_t *types = NULL;
    velo_error_code_t trc = velo_lang_typecheck_types(program, diag, &types);
    if (trc != VELO_SUCCESS) {
        return trc;
    }
    /* REACHABILITY PRUNING, and it runs HERE —
     * after the check, before a single gate — for two reasons that are both
     * about what the tree looks like at this instant. The check has just
     * finished rewriting it (meta forms folded, macros expanded, generics
     * monomorphized into minted clone names, `@derive` methods injected,
     * `const` references replaced by literals), so this is the first moment
     * the names in the tree are the names a backend will emit; and the check
     * above still saw the WHOLE program, so an unreached declaration with a
     * type error is still an error, exactly as before. Everything downstream
     * — every gate, every emitter, `--why-not-native`'s decline trace — then
     * walks the narrowed list, so a declaration this program never reaches
     * can neither be emitted nor decline it.
     *
     * AND THE NARROWED PROGRAM IS CHECKED AGAIN, because a recorded index is
     * relative to the list it was recorded over. The checker annotates a
     * method call with its RECEIVER-STRUCT INDEX (`call->aux`, read back by
     * struct_by_index): drop a struct ahead of it and the index now names a
     * different one. Measured, not reasoned — the first version of this pass
     * reused the recording above and emitted a call to
     * `model.Classifier::dim` for `datasets.Vocab::dim`, taking out twelve
     * test_lang_codegen cases with an undeclared-function error. Re-checking
     * instead of renumbering the annotations keeps the emitter's world
     * derived from exactly one declaration list, so there is no second
     * numbering to keep in step.
     *
     * A FAILURE THERE IS THIS PASS'S OWN BUG, not the program's: the full
     * program just checked clean, so a name that fails to resolve is a
     * reachability edge the walk missed. It is reported (the diagnostic names
     * the unresolved name) rather than swallowed — which is why a missed edge
     * surfaces as a loud front-end error before a byte of C is written. */
    velo_lang_prune_t prune = {0};
    velo_error_code_t urc = velo_lang_prune_apply(program, &prune);
    if (urc != VELO_SUCCESS) {
        velo_lang_typeinfo_free(types);
        return urc;
    }
    if (prune.applied) {
        velo_lang_typeinfo_t *ptypes = NULL;
        velo_error_code_t rerc =
            velo_lang_typecheck_types(program, diag, &ptypes);
        if (rerc != VELO_SUCCESS) {
            velo_lang_typeinfo_free(ptypes);
            velo_lang_prune_restore(program, &prune);
            velo_lang_typeinfo_free(types);
            return rerc;
        }
        velo_lang_typeinfo_free(types);
        types = ptypes;
    }
    /* A HOIST REWRITE IS CHECKED AGAIN like a prune, for its own reason: the
     * temps it minted are bindings the checker has to type. The hoist answers
     * from the spawn graph, and a nested call is already an edge there, so
     * nothing it does can make a further call park: one round is the fixpoint.
     * That holds for File reads because the re-check adds no site on a
     * rewritten tree (PROGRAM's ival; velo/lang/file_park_plan.h).
     * A rewrite the checker then refuses is a shape the hoist cannot spell, a
     * decline like any other: the VM still runs the program. */
    bool hoisted = false;
    velo_error_code_t rc =
        codegen_emit_unit(program, out, lib_mode, lib_hdr, lib_prefix,
                          lib_hdr_name, module_name, diag, &hoisted, trace);
    if (rc == VELO_SUCCESS && hoisted) {
        velo_lang_typeinfo_t *htypes = NULL;
        rc = velo_lang_typecheck_types(program, diag, &htypes);
        if (rc == VELO_SUCCESS) {
            velo_lang_typeinfo_free(types);
            types = htypes;
            rc =
                codegen_emit_unit(program, out, lib_mode, lib_hdr, lib_prefix,
                                  lib_hdr_name, module_name, diag, NULL, trace);
        } else {
            velo_lang_typeinfo_free(htypes);
            (void)CG_DECLINE(NULL, "the park hoist's rewrite does not "
                                   "re-check (codegen_park_hoist.c)");
            if (diag != NULL) {
                memset(diag, 0, sizeof *diag);
                diag->error = VELO_CG_UNSUPPORTED;
                snprintf(diag->msg, sizeof diag->msg, "%s",
                         "the C backend cannot natively compile this program");
            }
            rc = VELO_CG_UNSUPPORTED;
        }
    }
    velo_lang_prune_restore(program, &prune);
    velo_lang_typeinfo_free(types);
    return rc;
}

typedef struct {
    const velo_ast_node_t *program;
    FILE *out;
    bool lib_mode;
    FILE *lib_hdr;
    const char *lib_prefix;
    const char *lib_hdr_name;
    const char *module_name;
    velo_lang_eval_diag_t *diag;
    cg_scope_trace_t *trace;
    velo_error_code_t rc;
} codegen_call_t;

/* codegen_emit_untimed under VELO_CHECK_STATS (checkstats.h): the
 * recording check it runs first is timed as its own phases, so EMIT_C is the
 * emit alone. */
static void
codegen_call(void *arg)
{
    codegen_call_t *c = arg;
    VELO_CHECKSTATS_BEGIN(VELO_CHECKSTATS_EMIT_C);
    c->rc = codegen_emit_untimed(c->program, c->out, c->lib_mode, c->lib_hdr,
                                 c->lib_prefix, c->lib_hdr_name, c->module_name,
                                 c->diag, c->trace);
    VELO_CHECKSTATS_END(VELO_CHECKSTATS_EMIT_C);
}

static velo_error_code_t
codegen_emit(const velo_ast_node_t *program, FILE *out, bool lib_mode,
             FILE *lib_hdr, const char *lib_prefix, const char *lib_hdr_name,
             const char *module_name, velo_lang_eval_diag_t *diag,
             cg_scope_trace_t *trace)
{
    codegen_call_t c = {program,    out,          lib_mode,    lib_hdr,
                        lib_prefix, lib_hdr_name, module_name, diag,
                        trace,      VELO_SUCCESS};
    velo_lang_front_stack_call(codegen_call, &c);
    return c.rc;
}

velo_error_code_t
velo_lang_codegen_c(const velo_ast_node_t *program, FILE *out,
                    velo_lang_eval_diag_t *diag)
{
    return codegen_emit(program, out, false, NULL, NULL, NULL, NULL, diag,
                        NULL);
}

bool
velo_lang_codegen_scope_trace(const velo_ast_node_t *program, FILE *out)
{
    FILE *sink = velo_lang_scratch_file();
    if (sink == NULL || out == NULL) {
        if (sink != NULL) {
            fclose(sink);
        }
        return false;
    }
    cg_scope_trace_t trace = {.out = out, .done = false};
    velo_lang_eval_diag_t diag = {0};
    (void)codegen_emit(program, sink, false, NULL, NULL, NULL, NULL, &diag,
                       &trace);
    fclose(sink);
    return trace.done;
}

/* Copies the whole of scratch stream @p src (written from its start) to
 * @p dst; false when a read, seek or write failed. */
static bool
header_commit(FILE *src, FILE *dst)
{
    if (fflush(src) != 0 || fseek(src, 0, SEEK_SET) != 0) {
        return false;
    }
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, src)) > 0) {
        if (fwrite(buf, 1, n, dst) != n) {
            return false;
        }
    }
    return ferror(src) == 0;
}

/* Names a header-buffering failure in @p diag (the driver prints its msg). */
static void
header_fail(velo_lang_eval_diag_t *diag, velo_error_code_t rc, const char *msg)
{
    if (diag != NULL) {
        diag->error = rc;
        snprintf(diag->msg, sizeof diag->msg, "%s", msg);
    }
}

velo_error_code_t
velo_lang_codegen_lib(const velo_ast_node_t *program, FILE *out, FILE *header,
                      const char *prefix, const char *header_name,
                      velo_lang_eval_diag_t *diag)
{
    if (program == NULL || out == NULL || header == NULL || prefix == NULL ||
        header_name == NULL) {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    /* The header is buffered in a scratch file (the portable seam: Windows
     * has no memory stream) and committed only when the whole unit emitted,
     * so a declined program leaves no half-written ABI beside a .c that was
     * itself discarded. The two outputs are one artifact; committing one
     * without the other is the shape a stale header has. */
    FILE *hmem = velo_lang_scratch_file();
    if (hmem == NULL) {
        header_fail(diag, VELO_ERROR_OUT_OF_MEMORY,
                    "cannot buffer the library header (no scratch file)");
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    velo_error_code_t rc = codegen_emit(program, out, true, hmem, prefix,
                                        header_name, NULL, diag, NULL);
    if (rc == VELO_SUCCESS && !header_commit(hmem, header)) {
        header_fail(diag, VELO_ERROR_FILE_READ,
                    "writing the library header failed");
        rc = VELO_ERROR_FILE_READ;
    }
    fclose(hmem);
    return rc;
}

velo_error_code_t
velo_lang_codegen_module(const velo_ast_node_t *program, FILE *out,
                         const char *name, velo_lang_eval_diag_t *diag)
{
    if (program == NULL || out == NULL || name == NULL || name[0] == '\0') {
        return VELO_ERROR_INVALID_ARGUMENT;
    }
    /* ONE OUTPUT, unlike `--emit-lib`'s two. A module has no generated header:
     * its whole ABI is the fixed `velo_module_manifest_t` the loader already
     * knows, reached by the symbol name `velo_module_<name>` (static) or by
     * the fixed `velo_module_entry` export (plugin). Nothing about the unit is
     * a promise a host compiles against, so there is nothing to declare. */
    return codegen_emit(program, out, false, NULL, NULL, NULL, name, diag,
                        NULL);
}
