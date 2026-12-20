/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file compiler_internal.h
 * @brief VM compiler seam: the compile state and the helpers shared by the
 * compiler_*.c files.
 *
 * compiler_t (one body's compile state) and the functions the bytecode
 * compiler's files call across each other: emission and the constant pools
 * (compiler_emit.c), descriptors and layouts (compiler_desc.c), the local-slot
 * table (compiler_locals.c), expression lowering (compiler_expr.c,
 * compiler_expr_core.c, compiler_expr_call.c), statements (compiler_stmt.c),
 * exits and landings (compiler_exit.c), and the driver (compiler.c).
 */

#ifndef VELO_LANG_COMPILER_INTERNAL_H
#define VELO_LANG_COMPILER_INTERNAL_H

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/bytecode.h"
#include "velo/lang/cancel_plan.h"  /* the cancel chain */
#include "velo/lang/capture_plan.h" /* every lambda's captures */
#include "velo/lang/escape.h"       /* VELO_LANG_LL_DEST_MAX */
#include "velo/lang/exit_plan.h"    /* every escape's obligations */
#include "velo/lang/extern_ffi.h"   /* @extern descriptor table */
#include "velo/lang/extern_plan.h"  /* the recorded @extern plan */
#include "velo/lang/fault_plan.h"   /* every statement's fault position (S5) */
#include "velo/lang/gen_plan.h"     /* the NAME row, the S1 recorder */
#include "velo/lang/lang_limits.h"  /* the checker-enforced limits */
#include "velo/lang/lexer.h" /* VELO_LANG_MAX_INDENT (Domain-name stack bound) */
#include "velo/lang/recursion_plan.h" /* the frame budget's guard points */
#include "velo/lang/struct.h"         /* the layout stamps */
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/lang/value.h"
#include "velo/lang/vm.h"
#include "velo/types.h"

/* Upper bounds the checker enforces (lang_limits.h): `case` arms in one
 * `select` (a compile-time patch list on the C stack), defers armed at once,
 * and loops nested in one body. */
#define VELO_LANG_MAX_SELECT_CASES 32
#define VELO_LANG_MAX_DEFERS 32
#define VELO_LANG_MAX_LOOP_DEPTH 32
_Static_assert(VELO_LANG_MAX_SELECT_CASES == VELO_LANG_LIMIT_SELECT_ARMS &&
                   VELO_LANG_MAX_DEFERS == VELO_LANG_LIMIT_DEFERS &&
                   VELO_LANG_MAX_LOOP_DEPTH == VELO_LANG_LIMIT_LOOP_DEPTH,
               "the VM's compile-time bounds are the checker's limits");
_Static_assert(VELO_LANG_MAX_ARGS >= VELO_LANG_LIMIT_METHOD_PARAMS,
               "a VM call binds every method parameter the checker admits");

/* The names of one function whose received channel a CHAN_REBIND releases
 * (compiler_t::chan_holds). */
#define VELO_LANG_CHAN_HOLDS_MAX 16

/* Lexically nested `with Domain()` blocks in one task body. The VM's
 * VELO_VM_MAX_DOMAIN_DEPTH (vm.c) is a different axis — a DYNAMIC recursion
 * ceiling with no lexical bound, currently also 64 but deliberately not
 * derived from this one; changing it does not change this.
 *
 * It was 16, under a comment claiming the lexer's 64-level indentation cap made
 * it unreachable. That was FALSE, and a review measured it: 17 lexical levels
 * hit it, so it was a silent user-facing limit dressed as an array guard — and
 * a reader trusting the comment could have deleted it as dead code. Sized TO
 * the lexer's cap (one definition, lexer.h) the lexer genuinely does refuse
 * first (every block costs an indentation level), so this is the backstop it
 * claims to be — and the sizes cannot drift apart into re-making the
 * measured-false claim. The limit a program can actually reach is the VM's,
 * through recursion in a Domain-opening helper, which has no lexical bound at
 * all. */
#define VELO_LANG_MAX_DOMAIN_DEPTH VELO_LANG_MAX_INDENT

typedef struct {
    /* True once the leading caller-bound slots are in place (a task's
     * parameters, a lambda's captures + params). It exists for the assert in
     * local_append: a NAMED body binding created at pc 0 would be
     * indistinguishable from a parameter, and velo_local_entry_t's "0 = bound
     * by the caller" category — which velo_lang_debug_local_defined reads —
     * would silently start reporting it as in scope everywhere. The invariant
     * is maintained by seven independent call sites each emitting its value
     * before defining the slot, and a violation is otherwise silent, so the
     * corpus sweep that established it is made permanent here. */
    bool prologue_done;
    /* The body is an eligible CALL scope (the exit plan's call_rewinds): a
     * SCOPE_MARK 0 at entry, a rewind at every `return` and at the end
     * (emit_call_rewind), the loops' slots shifted by one (scope_slot).
     * Set by compile_one for a task body only, never for a lambda's. */
    bool call_rewinds;
    /* The hidden local a carried `str` / `bytes` result passes through
     * across the rewind, or -1 (a word result, or no CALL scope). */
    int call_ret_slot;
    /* 1 + the hidden local of each destination parameter (the exit plan's
     * ll_dest_params, the chunk's ll_dests), 0 for none: the region its
     * call named (MM v4 slice C). Set by compile_one for a task body only. */
    int ll_dest_slot1[VELO_LANG_LL_DEST_MAX];
    velo_chunk_t *chunk;
    /* THE SLOT TABLE LIVES IN THE CHUNK (chunk->locals / nlocals), not here:
     * it is both the compiler's name -> index map and the debug info a debugger
     * reads at a stop (D0 slice 4), and one array cannot drift from itself. */
    /* A name lookup sees only the rows at or above this index: compiling a
     * parameter's or field's DEFAULT raises it to nlocals (co_default_scope_
     * enter), so no caller local shadows a name the default reads, as the
     * checker's sym_floor hides them. */
    size_t local_floor;

    /* The program's function table, for resolving calls by index; NULL when
     * compiling a single task standalone (no user calls resolvable). */
    velo_lang_function_t
        *fns; /* the program function table (writable: lambda chunks) */
    size_t nfns;
    /* The program's @extern binding table (out_program->externs), for emitting
     * VELO_OP_EXTERN_CALL when a callee is a foreign function. NULL/0 on the
     * single-task path (no extern calls resolvable there). */
    const velo_lang_extern_desc_t *externs;
    size_t nexterns;
    /* The program's struct-layout intern table (out_program->layouts):
     * what a constructor site's MAKE_STRUCT stamp is interned in
     * (add_slayout). NULL on the single-task path, where no struct can be
     * constructed (co_struct_lookup needs the program). */
    velo_lang_struct_layouts_t *layouts;
    /* The program AST, for resolving struct constructions by name (a callee
     * that names a struct). NULL on the single-task path. */
    const velo_ast_node_t *program;
    /* The TASK whose body this compiler_t compiles — what the
     * scope predicate walks a loop against. NULL for a lambda chunk and on the
     * single-task path: no loop of such a chunk rewinds. */
    const velo_ast_node_t *task_decl;
    /* THE GEN PLAN of a generator body whose abandoned instance runs code
     * (velo_lang_gen_owes_close), or NULL: its points' CLOSE
     * rows become the close landings after HALT (compile_gen_close_
     * landings), keyed on each GEN_YIELD's resume pc (@c gyields, in
     * emission order). */
    velo_lang_gen_plan_t *gplan;
    struct {
        uint32_t resume_pc;
        const velo_ast_node_t *node; /* the YIELD */
    } *gyields;
    size_t ngyields;
    size_t gyields_cap;
    /* The GEN_YIELDs emitted into this chunk so far: the ordinal the gen
     * plan's S1 recorder notes each with (gen_plan.h; Debug builds). */
    uint32_t gen_yields;
    /* The module whose body is being compiled — what fn_lookup scopes names to.
     * The VM re-resolves names rather than reading the checker's recorded call
     * kind, so it must apply the SAME scope rule or the two disagree: with
     * `from math import hypot` in scope, an unfiltered lookup finds math's
     * @extern sqrt and emits a foreign call where the checker resolved the
     * NATIVE sqrt builtin. Both return 42.0, so the divergence is silent —
     * until a build without libffi, where it fails outright. */
    uint16_t cur_mod;
    /* THE SOURCE POSITION every instruction emitted from here on is stamped
     * with (T2b): the STATEMENT being compiled, set by compile_stmt and
     * restored on the way out so a nested statement does not leak its position
     * to the rest of the enclosing block. Zero means "unknown" and emits no
     * table row — a fault there reports without a position rather than with a
     * wrong one.
     *
     * STATEMENT granularity, not expression, and that is a CROSS-BACKEND
     * decision rather than a shortcut: the C backend records a fault's site at
     * the per-statement latch guard it already emits, so a finer VM position
     * would make the two backends disagree about where the same fault is —
     * this project's costliest defect class. */
    uint32_t cur_line;
    uint32_t cur_col;
    /* The module the statement at cur_line is written in, whose path the
     * position row carries. Kept apart from cur_mod: a default argument
     * resolves its names in the callee's module but runs as part of the
     * CALLING statement, so its fault names the caller's file. */
    uint16_t pos_mod;
    /* THE DOMAIN STACK: one entry per enclosing `with Domain() as d:` being
     * compiled, innermost LAST — the compile-time mirror of the VM's scope
     * stack (vm.c's vm_scope_t), and it has to be a stack for the same reason
     * that one does. A single level was enough only while a nested Domain was
     * REJECTED; lifting that gate made every escape edge (compiler_exit.c)
     * under-join by one scope per level, which is silent — the escape cancelled
     * the outer block's children instead of waiting for them.
     *
     * `name`/`len` validate `spawn … inside d` and `d.cancel()` at compile time
     * against the INNERMOST entry, so an inner block shadows an outer one and
     * naming an enclosing Domain is a clean "unknown domain" error (addressing
     * an outer scope needs a scope index on the opcodes — its own slice).
     *
     * What an ESCAPE out of the block owes — the body's own defers, the
     * block's DOMAIN_JOIN, then the same for each enclosing scope — is the
     * exit plan's (xplan below), not a mark kept here. */
    struct {
        const char *name;
        uint32_t len;
    } domains[VELO_LANG_MAX_DOMAIN_DEPTH];
    /* THE EDGE BEING EMITTED, for the exit plan's S0 recorder (exit_plan.h):
     * the escaping statement / `!` whose obligations the defer emission
     * (compiler_exit.c) belongs to, a BLOCK at its own fall-through, or NULL.
     * Written and read only to NOTE what was emitted — it decides nothing, so
     * the bytecode is the same with or without a recorder. */
    const velo_ast_node_t *exit_rec_key;
    int n_domains;
    /* co->n_loops as the innermost defer BODY EMISSION began, or -1 when not
     * emitting one. The checker rejects a break/continue that would leave a
     * defer body, but a compile that SKIPPED the checker still reaches here —
     * and there it is not a miscompile but a CRASH: the break's own exit-defer
     * range still holds the defer being emitted, so it re-emits itself until
     * the C stack overflows. Same posture as the `@if`/`@for` arms of the
     * statement and expression compilers. */
    int defer_emit_n_loops;
    /* Stack of the enclosing loops (innermost last) so `break` / `continue`
     * find their target. `continue_target` is the loop's re-test PC; the break
     * JUMPs are threaded into `break_chain` (each holds the previous break's
     * instruction index in its operand) and patched to the loop's end together;
     * `pop_on_break` is the operand slots a break must discard first (the
     * 2-slot FOR_ITER iterator pair for a `for`, 0 for a `while`). */
    struct {
        const velo_ast_node_t *node; /* the FOR / WHILE (S0 recorder id) */
        int continue_target;
        int break_chain;
        int pop_on_break;
        bool range_owned;  /* the iterator pair's range is the header's own
                              (VELO_MAKE_RANGE_LOOP): the edge that discards
                              the pair frees it (VELO_OP_POP_RANGE). */
        bool gen_on_break; /* a lazy generator loop: break frees the instance
                              (VELO_OP_GEN_FREE pops it) instead of plain
                              POPs — eager reclaim on early exit. The EDGE
                              emits the exit plan's GEN_FREE; this flag is the
                              loop's own lowering, which that read is checked
                              against. */
        int gen_slot;      /* a lazy level some `!` edge frees —
                              the hidden local its instance handle is
                              copied into at GEN_MAKE, so a propagate
                              edge, which leaves mid-expression with the
                              handle buried under the expression's
                              operands, can LOAD it for its GEN_FREE; -1
                              for every other level. */
        bool rewinds;      /* an eligible ITERATION scope — the
                              loop marked scope slot <its index> before its top,
                              and every exit edge of a pass rewinds to it (after
                              the pass's defers and Domain joins). */
        bool instance;     /* a lazy generator loop that is an
                              eligible INSTANCE scope — slot <its index> was
                              marked before the receiver/arguments/GEN_MAKE,
                              and the loop's END rewinds to it once: the
                              shared exhaustion/break landing (for a
                              fallible pull, past the failed-exit guard), and
                              every break/continue edge that LEAVES the
                              level for
                              an outer target (after its GEN_FREE). A
                              continue of this loop stays in the instance;
                              return/fail emit none (GEN_FREE only). */
        bool is_coop;      /* this frame's own node->flag (a `coop for`/
                             `coop while`), recorded but currently UNREAD —
                             DEC-63-5's aside asked whether the VM could
                             charge each crossed coop level's tick trivially
                             on a named multi-level break/continue. Censused
 and found NOT to apply: an
                             ordinary, UNNAMED single-level break/continue
                             already skips its own loop's coop-tick charge
                             unconditionally on every exit — the tick sits
                             only on the fall-through tail
                             (`compile_block(body); if (flag) COOP_TICK;
                             JUMP top;`), and both BREAK's jump to
                             break_chain and CONTINUE's jump to
                             continue_target bypass that tail identically,
                             never reaching it. So the "skipped tick" a
                             multi-level jump leaves on each intervening
                             level is exactly what an equivalent hand-written
                             CHAIN of nested single-level breaks would also
                             skip (one loop's own final, never-repeated
                             iteration, once per crossed level) — bounded by
                             nesting depth, not a new gap, and adding an
                             extra charge here would be NEW, asymmetric
                             behavior relative to that existing rule, not a
                             generalization of it. Left set (free — a single
                             bool assignment already made at each of the
                             three loop-push sites) as the census artifact
                             for whichever future slice re-examines
                             DEC-63-5's native side. Always false for a
                             generator-pull `for` frame: its node->flag is
                             forced off (for_iter_gen_fn is skipped for
                             `coop for`), so this field need not be set
                             there. */
    } loops[VELO_LANG_MAX_LOOP_DEPTH];
    int n_loops;
    /* Armed `defer:` / `errdefer:` blocks (the DEFER nodes), in declaration
     * order, BLOCK-SCOPED: compile_block records a mark
     * on entry and at its fall-through emits its own defers (down to the
     * mark, LIFO, non-error) and pops them. An ESCAPE does not read this
     * stack: what a return/fail/`!`/break/continue owes is the exit plan's
     * (xplan). Bodies are EMITTED (duplicated) at each edge.
     * The checker bans return/fail/`!` AND break/continue inside a defer
     * body, so emitting one cannot recurse into exit emission.
     * break/continue would be the counterexample — leaving a
     * defer body would re-enter the body being emitted and overflow the C
     * stack — which is why defer_emit_n_loops backs that claim up in the
     * compiler itself instead of leaving it resting on the checker alone. */
    const velo_ast_node_t *defers[VELO_LANG_MAX_DEFERS];
    int n_defers;
    /* THE CANCEL PLAN of the body being compiled, or NULL:
     * built only for a CHECKED body that holds a `defer` (velo_lang_cancel_
     * body_has_defer), so every other chunk compiles exactly as before.
     * emit_park looks each park up here and records its resume pc and chain
     * head in `cnotes`; compile_one turns those into the chunk's
     * cancel_heads once the landings after HALT have addresses. */
    velo_lang_cancel_plan_t *cplan;
    /* THE EXIT PLAN of the body being compiled (exit_plan.h), built for EVERY
     * body: what each escape owes — the defers / errdefers, the Domain joins,
     * the GEN_FREEs and REWINDs, in run order — is read from here at the escape
     * (emit_exit_obs and its siblings), never re-derived from this compiler's
     * own defer / Domain / loop stacks. A lambda body's sub-compile borrows its
     * task's. */
    velo_lang_exit_plan_t *xplan;
    /* THE FAULT PLAN of the body being compiled (fault_plan.h): the position
     * every statement, head and lambda blames a fault on — THE POSITION RULE
     * computed once — read into cur_line / cur_col by compile_stmt,
     * compile_head and compile_lambda, never re-derived from the node here. A
     * lambda body's sub-compile borrows its task's. */
    velo_lang_fault_plan_t *fplan;
    /* THE CAPTURE PLAN of the whole program (capture_plan.h): every lambda's
     * captured locals, in the order MAKE_CLOSURE pushes them -- read by
     * compile_lambda, never re-derived from this compiler's slot table (which
     * answers only "which slot", once the plan has said "which names"). NULL on
     * the single-task path, where a lambda is refused anyway. A lambda body's
     * sub-compile borrows its task's. */
    const velo_lang_capture_plan_t *capplan;
    /* THE RECURSION PLAN of the whole program (recursion_plan.h): the calls
     * that check the frame budget (emit_park stamps VELO_INSTR_DEPTH_GUARD).
     * NULL on the single-task path. A lambda body's sub-compile borrows its
     * task's. */
    const velo_lang_recursion_plan_t *rplan;
    /* THE RECORDED @extern PLAN of the whole program (extern_plan.h): the
     * coroutine spawn reads its callee's table index from it (coro_lookup).
     * NULL on the single-task path. A lambda body's
     * sub-compile borrows its task's. */
    const velo_lang_extern_plan_t *extplan;
    /* The body is compiled inside a PROGRAM (every entry compiles a
     * type-checked decl; this is the program-less
     * single-task entry's difference): every task / struct name the checker
     * resolved is then read off the node (resolved_decl,
     * DEC-563-5), and the by-name lookups answer only the program-less
     * velo_lang_compile_task. A lambda body's sub-compile inherits its
     * task's. */
    bool checked;
    struct {
        uint32_t resume_pc;
        int32_t head; /* velo_lang_cancel_plan_run_head, -1 = nothing */
    } *cnotes;
    size_t ncnotes;
    size_t cnotes_cap;
    /* THE FAULT HEADS (docs/defer-on-cancel-design.md §10): from each noted
     * pc on, a fault runs the chain from obligation `ob` (-1 = nothing) —
     * compile_cancel_landings turns them into the chunk's fault_heads. Only
     * with a cancel plan. `fault_cur` is the head in force; inside an
     * exit-edge defer body (`fault_forced`) it is that edge's FLOOR, the
     * head the frame resumes owing once the edge is done, never the plan's
     * per-statement answer (which would rerun the edge's own defers). */
    struct {
        uint32_t pc;
        int32_t ob;
    } *fnotes;
    size_t nfnotes;
    size_t fnotes_cap;
    int32_t fault_cur;
    bool fault_forced;
    /* An operand compile_expr_chain has ALREADY compiled onto the stack: the
     * next compile_expr of exactly this node is a no-op. */
    const velo_ast_node_t *left_done;
    /* The comparison chain whose links are being compiled (compile_chain):
     * a VELO_AST_CHAIN_REF loads operand k from chain_slots[k], or, when
     * that is CHAIN_REREAD, compiles chain_node's operand k again. */
    const velo_ast_node_t *chain_node;
    const int *chain_slots;
    /* A `for` header's own `range(...)` call: its range object lives only
     * in the loop's iterator slot, so MAKE_RANGE marks it the loop's. */
    const velo_ast_node_t *loop_range;
    /* The hidden hold-index local (CHAN_REBIND) of each name whose received
     * channel is released at its next receive (chan_bind_plan.h). A name
     * past the table keeps the pool hold. */
    struct {
        const char *name;
        uint32_t len;
        int slot;
    } chan_holds[VELO_LANG_CHAN_HOLDS_MAX];
    size_t nchan_holds;
    /* Set by MAKE_RANGE's emission when it marked loop_range's call. */
    bool loop_range_marked;
    /* Compiling a LANDING body (after HALT): a park in it (file I/O — the
     * only wait S0 allows in a defer) is resumed IN PLACE by the cancel
     * driver, never looked up, so it is not keyed. */
    bool in_landing;
    bool failed;
    velo_error_code_t error;
    uint32_t err_line;
    uint32_t err_col;
    char err_msg[VELO_LANG_EVAL_ERROR_MAX];
} compiler_t;

/* The task @p node names — a USER_TASK CALL (a SPAWN's too), a task used as
 * a value (a bare IDENT or a module-member ATTR), a reflection ATTR's base
 * IDENT: on a checked body the checker's stamp (no stamp = no task: -1); on
 * the program-less compile @p by_name, the caller's own lookup (evaluated
 * only then). */
#define TASK_FN(co, node, by_name)                                             \
    ((co)->checked ? fn_of_decl((co), (node)->resolved_decl) : (by_name))

/* The STRUCT_DECL a constructor CALL @p node builds: on a
 * checked body the checker's stamp (a CALL that is not a struct
 * constructor = NULL — a task call's stamp is a TASK_DECL); on a
 * program-less compile @p by_name, evaluated only then. */
#define CTOR_DECL(co, node, by_name)                                           \
    ((co)->checked ? ctor_stamp(node) : (by_name))

/* A compiler restatement of a rule the CHECKER already refuses (DEC-546-7, the
 * VM-side twin of codegen_internal.h's CG_CHECKER_BELT): reaching it means the
 * compile ran without the checker, or the checker rule drifted. Asserts FIRST
 * (Debug aborts, so a drifted rule cannot hide behind the loud failure) and
 * THEN fails as `co_fail` does (Release / NDEBUG: a clean compile error, never
 * a mislowering). The assert comes first on purpose: written the other way
 * round it would be dead. The trailing arguments are co_fail's format and its
 * arguments. */
#define CO_CHECKER_BELT(co, code, at, ...)                                     \
    do {                                                                       \
        assert(false && "checker rule drifted: " #__VA_ARGS__);                \
        co_fail((co), (code), (at), __VA_ARGS__);                              \
    } while (0)

/* Defined in compiler_emit.c. */
const velo_ast_node_t *co_struct_lookup(const compiler_t *co, const char *name,
                                        uint32_t len);
bool name_is(const velo_ast_node_t *node, const char *name);
const velo_ast_node_t *enum_decl_lookup(const compiler_t *co, const char *name,
                                        uint32_t len);
int fn_lookup(const compiler_t *co, const char *name, uint32_t len);
int module_fn_lookup(const compiler_t *co, const char *base, uint32_t blen,
                     const char *member, uint32_t mlen);
const velo_ast_node_t *module_struct_lookup(const compiler_t *co,
                                            const char *base, uint32_t blen,
                                            const char *member, uint32_t mlen);
int fn_of_decl(const compiler_t *co, const velo_ast_node_t *decl);
const velo_ast_node_t *ctor_stamp(const velo_ast_node_t *call);
const velo_ast_node_t *module_enum_lookup(const compiler_t *co,
                                          const char *base, uint32_t blen,
                                          const char *member, uint32_t mlen);
int extern_index_of(const velo_lang_extern_desc_t *externs, size_t n,
                    const velo_ast_node_t *decl);
void co_fail(compiler_t *co, velo_error_code_t code, const velo_ast_node_t *at,
             const char *fmt, ...);
void note_rkind(compiler_t *co, int at, velo_vm_kind_t kind);
void note_rkind_view(compiler_t *co, int at, velo_vm_kind_t kind, int32_t view);
void note_spawn_site(compiler_t *co, int at, const char *task,
                     uint32_t task_len, uint32_t borrow_mask);
velo_vm_kind_t node_slot_kind(const velo_ast_node_t *node);
const velo_lang_type_t *select_case_type(const velo_ast_node_t *arm);
int emit(compiler_t *co, velo_opcode_t op, int32_t arg);
int emit_rk(compiler_t *co, velo_opcode_t op, int32_t arg, velo_vm_kind_t kind);
void note_gen_yield(compiler_t *co, int at, const velo_ast_node_t *node);
/* The region operand (VELO_LL_ARG's dslot1) of a long-lived op for store
 * @p store, or for placed value @p placed: 0 for the frame's own region,
 * else 1 + the hidden local of the store's destination parameter (the exit
 * plan's ll_dests). */
int32_t ll_dest_arg(compiler_t *co, const velo_ast_node_t *store);
int32_t ll_placed_dest_arg(compiler_t *co, const velo_ast_node_t *placed);

int emit_park(compiler_t *co, velo_opcode_t op, int32_t arg,
              const velo_ast_node_t *node, int32_t joining_scope);
const velo_ast_node_t *exit_rec_enter(compiler_t *co,
                                      const velo_ast_node_t *key);
void emit_join_park_owing(compiler_t *co, const velo_ast_node_t *node,
                          int scope, int32_t owing);
int add_const(compiler_t *co, velo_lang_value_t v, velo_vm_kind_t kind);
int add_const_int(compiler_t *co, int64_t v);
int add_const_bool(compiler_t *co, bool v);
int add_const_none(compiler_t *co);
int store_str_lit(compiler_t *co, char *bytes, size_t n);
int add_str_lit(compiler_t *co, const char *lexeme, uint32_t len);

/* Defined in compiler_desc.c. */
int store_print_type(compiler_t *co, const velo_lang_type_t *ty, bool rendered);
void emit_cow_local(compiler_t *co, int slot, const velo_ast_node_t *root);
int store_eq_desc(compiler_t *co, const velo_lang_type_t *ty);
int store_native_arg_kinds(compiler_t *co, const velo_ast_node_t *const *items,
                           const velo_lang_type_kind_t *kinds, size_t argc);
int add_sdecl(compiler_t *co, const velo_ast_node_t *sdecl);
const velo_lang_struct_layout_t *layout_for(compiler_t *co,
                                            const velo_ast_node_t *sdecl,
                                            const velo_ast_node_t *node,
                                            const velo_lang_type_t *rt);
int ctor_slayout(compiler_t *co, const velo_ast_node_t *sdecl,
                 const velo_ast_node_t *node);
int32_t field_arg(compiler_t *co, const velo_ast_node_t *at, int index,
                  const velo_lang_type_t *field_type);
int add_mcall(compiler_t *co, const char *name, uint32_t name_len, int argc,
              int argslots);
const velo_ast_node_t *method_decl_of(const velo_ast_node_t *sdecl,
                                      const char *name, uint32_t len);
int add_raw_str_lit(compiler_t *co, const char *src, size_t len);

/* Defined in compiler_locals.c. */
int local_get(const compiler_t *co, const char *name, uint32_t len);
int local_get_kind(const compiler_t *co, const char *name, uint32_t len,
                   velo_vm_kind_t kind);
/* Compile a DEFAULT in its declaration scope: hide every local row (the
 * caller's) and switch to the declaring module @p mod; returns the floor
 * co_default_scope_leave restores (the module is restored from @p saved_mod
 * there). */
size_t co_default_scope_enter(compiler_t *co, uint16_t mod);
void co_default_scope_leave(compiler_t *co, size_t saved_floor,
                            uint16_t saved_mod);
bool kind_is_cell(velo_vm_kind_t k);
velo_vm_kind_t type_slot_kind(const velo_lang_type_t *t);
int cow_root_slot(const compiler_t *co, const velo_ast_node_t *base,
                  const velo_ast_node_t **out_root);
int local_append(compiler_t *co, const char *name, uint32_t len,
                 const velo_lang_type_t *type);
int local_temp(compiler_t *co, const velo_lang_type_t *type);
int local_temp_kind(compiler_t *co, velo_vm_kind_t kind);
velo_vm_kind_t local_kind(const compiler_t *co, int slot);
void emit_load(compiler_t *co, int slot);
void emit_store(compiler_t *co, int slot);
void emit_pop_kind(compiler_t *co, velo_vm_kind_t kind);
void emit_int_to_bool(compiler_t *co);
void emit_widen_to(compiler_t *co, velo_vm_kind_t have, velo_vm_kind_t want);
void emit_load_as(compiler_t *co, int slot, velo_vm_kind_t kind);
void emit_return(compiler_t *co);
int local_define_kind(compiler_t *co, const char *name, uint32_t len,
                      const velo_lang_type_t *type, velo_vm_kind_t kind);
int local_define(compiler_t *co, const char *name, uint32_t len,
                 const velo_lang_type_t *type);
void local_table_trim(velo_chunk_t *ch);
void patch_jump(compiler_t *co, int jump_at);

/* Defined in compiler_expr.c. */
bool need_value_record(compiler_t *co, int fn, const velo_ast_node_t *at);
void compile_lambda(compiler_t *co, const velo_ast_node_t *node);
velo_lang_type_kind_t dict_value_kind(const velo_lang_type_t *v);
velo_lang_type_kind_t list_elem_kind(const velo_lang_type_t *t);
int32_t intern_tuple_kinds(compiler_t *co, const velo_lang_type_t *t,
                           size_t arity);
void compile_bound_args(compiler_t *co, const velo_bind_result_t *res,
                        const velo_ast_node_t *callee_decl, size_t first_param,
                        const velo_lang_type_kind_t *kinds);
/* compile_bound_args for a spawn of @p callee_decl: a by-reference argument
 * some later argument could still change is copied where it is evaluated
 * (velo_ast_bind_copy_shows), the rest by VELO_OP_SPAWN. */
void compile_spawn_bound_args(compiler_t *co, const velo_bind_result_t *res,
                              const velo_ast_node_t *callee_decl, bool pfor);
void compile_logical(compiler_t *co, const velo_ast_node_t *node);
bool node_is_int(const velo_ast_node_t *n);
bool node_is_char(const velo_ast_node_t *n);
bool node_is_float(const velo_ast_node_t *n);
bool node_is_string(const velo_ast_node_t *n);
bool node_is_ref(const velo_ast_node_t *n);
bool node_is_enum(const velo_ast_node_t *n);
const velo_ast_node_t *pattern_enum_decl(const velo_ast_node_t *n);
bool pattern_never_matches(const velo_ast_node_t *pat);
velo_lang_type_kind_t node_dict_key_kind(const velo_ast_node_t *n);
/* Compile @p key, the key operand of a keyed op over Dict / Set node @p c: a
 * key of a by-value `T | None` keyed container widens to its two-slot cell,
 * and the answer is then true (the op's VELO_KEY_CELL_ARG). */
bool compile_key_operand(compiler_t *co, const velo_ast_node_t *key,
                         const velo_ast_node_t *c);
velo_lang_type_kind_t node_dict_value_kind(const velo_ast_node_t *n);
velo_lang_type_kind_t node_elem_kind(const velo_ast_node_t *n);
velo_lang_type_kind_t chan_slot_kind(const velo_lang_type_t *t);
velo_lang_type_kind_t chan_elem_slot_kind(const velo_ast_node_t *chan_node);
velo_vm_kind_t iter_elem_kind(const velo_ast_node_t *iterable);
int32_t chan_type_arg(compiler_t *co, const velo_ast_node_t *chan_node,
                      const velo_lang_type_t *type, velo_lang_type_kind_t ek);
int32_t chan_elem_type_arg(compiler_t *co, const velo_ast_node_t *chan_node,
                           velo_lang_type_kind_t ek);
velo_lang_type_kind_t node_type_kind(const velo_ast_node_t *n);
void pack_for_iter_kind(compiler_t *co, int at, const velo_ast_node_t *iterable,
                        velo_vm_kind_t elem);
bool node_is_bool(const velo_ast_node_t *n);
void compile_tensor_binop(compiler_t *co, const velo_ast_node_t *a,
                          const velo_ast_node_t *b, int top);
void compile_tensor_int(compiler_t *co, const velo_ast_node_t *n);
int emit_jump_if_false(compiler_t *co, int target);
bool compile_fused_bind(compiler_t *co, const velo_ast_node_t *rhs);
int binop_int_typed(velo_token_kind_t op);
int binop_float_typed(velo_token_kind_t op);
bool const_int(const char *s, uint32_t n, velo_lang_value_t *out);
bool const_float(const char *s, uint32_t n, velo_lang_value_t *out);
bool const_duration(const char *s, uint32_t n, velo_lang_value_t *out);
void compile_task_call_with_fn(compiler_t *co, const velo_ast_node_t *node,
                               const velo_ast_node_t *callee, int fn);
/* Defined in compiler_expr.c: push the region destination call @p node
 * names for each of its callee's destination parameters (@p lc, the exit
 * plan's ll_calls row), above the arguments; false once compiling failed. */
bool compile_ll_dest_regions(compiler_t *co, const velo_ast_node_t *node,
                             const velo_lang_ll_call_t *lc);
bool node_widens_on_push(const velo_ast_node_t *node);
velo_lang_type_kind_t pushed_value_kind(const velo_ast_node_t *node);
void compile_expr(compiler_t *co, const velo_ast_node_t *node);
/* (compiler_expr_call.c) Push a socket or TLS call's `timeout=` value @p e as
 * its one-slot operand: an int as is, the literal None as
 * VELO_LANG_TIMEOUT_NONE, an `int | None` through TIMEOUT_OPT. True when the
 * value may be None: the caller sets its opcode's may-be-None bit
 * (velo/lang/io_timeout.h). */
bool compile_timeout_operand(compiler_t *co, const velo_ast_node_t *e);
/* Defined in compiler_bytesconv.c: compiles @p node when it is a bytes <->
 * Array conversion (`to_le_bytes`, `from_le_bytes`, `fs.read_into`) and
 * answers true; false leaves it to the other call arms. */
bool compile_bytesconv_call(compiler_t *co, const velo_ast_node_t *node);

/* compiler_shared.c: the shared collections (SHARED_* opcodes). */
/* A CALL the checker recorded as a shared-collection builtin: compiled, true;
 * any other call: false, nothing emitted. */
bool cc_shared_call(compiler_t *co, const velo_ast_node_t *node);
/* `d[k] = v` / `d[k] op= v` on a shared Dict (stmt->a is the INDEX). */
void cc_shared_assign(compiler_t *co, const velo_ast_node_t *stmt);
/* `del d[k]` on a shared Dict. */
void cc_shared_del(compiler_t *co, const velo_ast_node_t *stmt);
/* `with d.transaction():` (@p node, the TRANSACTION). */
void cc_shared_txn(compiler_t *co, const velo_ast_node_t *node);
bool shape_reached_backend_symbolic(compiler_t *co,
                                    const velo_ast_node_t *node);

/* Defined in compiler_expr_core.c. */
void compile_expr_core(compiler_t *co, const velo_ast_node_t *node);

/* Defined in compiler_expr_call.c: one VELO_AST_CALL node, called by
 * compile_expr_core. */
void compile_call_expr(compiler_t *co, const velo_ast_node_t *node);

/* Defined in compiler_stmt.c. */
void compile_block(compiler_t *co, const velo_ast_node_t *block);
void compile_stmt(compiler_t *co, const velo_ast_node_t *node);

/* Defined in compiler_exit.c. */
const velo_lang_exit_t *plan_exit(compiler_t *co, const velo_ast_node_t *esc);
void fault_note(compiler_t *co, int32_t ob);
int32_t fault_next_of(const compiler_t *co, const velo_lang_exit_ob_t *ob);
void emit_one_defer(compiler_t *co, const velo_ast_node_t *defer,
                    int32_t floor);
void emit_exit_obs(compiler_t *co, const velo_lang_exit_t *x,
                   const velo_ast_node_t *esc);
int loop_level_of(const compiler_t *co, const velo_ast_node_t *loop);
bool plan_loop_agrees(compiler_t *co, const velo_ast_node_t *esc, bool planned,
                      bool lowered);
void emit_fallthrough_defers(compiler_t *co, int down_to);
bool lazy_window(const compiler_t *co);
const velo_lang_exit_loop_t *plan_loop(compiler_t *co,
                                       const velo_ast_node_t *loop);
int scope_slot(const compiler_t *co, int li);
void emit_call_mark(compiler_t *co);
void emit_call_rewind(compiler_t *co);
void emit_scope_mark(compiler_t *co, int li);
void emit_scope_mark_slot(compiler_t *co, int li);
void emit_scope_rewind(compiler_t *co, int li);
void emit_carried_rewind(compiler_t *co, int li);
void emit_return_gen_frees(compiler_t *co, const velo_lang_exit_t *x);
void emit_propagate_gen_frees(compiler_t *co, const velo_lang_exit_t *x);
void emit_break_structure(compiler_t *co, const velo_lang_exit_t *x,
                          const velo_ast_node_t *esc, int li);
void begin_loop_scope(compiler_t *co, const velo_ast_node_t *loop);
const velo_lang_fault_site_t *plan_site(compiler_t *co,
                                        const velo_ast_node_t *node);
void compile_cancel_landings(compiler_t *co, int halt_at);
void compile_gen_close_landings(compiler_t *co);

/* Defined in compiler.c. */
const velo_lang_type_t *cc_resolve_tvar(const velo_lang_type_t *t);
int cc_resolve_call_slot(const velo_ast_node_t *decl,
                         const velo_ast_node_t *call);
void extern_view_field(const velo_ast_node_t *sdecl, int idx, uint16_t *off,
                       uint8_t *kind);
int coro_lookup(const compiler_t *co, const char *name, uint32_t len,
                const velo_ast_node_t **out_decl);

#endif /* VELO_LANG_COMPILER_INTERNAL_H */
