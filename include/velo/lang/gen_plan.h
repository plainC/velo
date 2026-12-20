/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file gen_plan.h
 * @brief The shared GENERATOR PLAN (design in
 *        docs/generators-design.md §4.1): per body, the rows both
 *        generator machines read -- the backend-neutral NAME, the RESUME
 *        POINTS in order, the LIVE SET at each, and the STORAGE of every
 *        instance the body pulls lazily.
 *
 * THE PROBLEM IT NAMES (§1.5). Each backend keeps its own suspend/resume
 * machine: the VM a heap record per instance
 * whose resume point is a saved pc and which keeps EVERYTHING alive across
 * a yield (the whole frame, the
 * compiler-hidden slots included); native a step function whose resume
 * points are numbered by its own walker's counter and whose state struct
 * persists every param and local. Both over-approximate what survives a
 * yield, each by its own rule. This plan computes the rows ONCE, over the
 * CHECKED AST, from the same lexical walk the other plans read (plan_walk.h:
 * the yields, the chain armed at each, the enclosing loops), plus the exit
 * plan's loop table and edges -- the K3 "lowering plan" shape of
 * exit_plan.h / fault_plan.h / capture_plan.h.
 *
 * THE ROWS.
 * - NAME: @ref velo_lang_gen_plan_decl_name -- a method as `Struct.method`,
 *   a module joint as `.`, a clone's `___G___` as `[...]`: the `<decl>`
 *   --trace-gen prints on both backends (gen_trace.h) and the plan's own
 *   header line.
 * - RESUME POINTS: every YIELD of a generator body, numbered 1..N in the
 *   walk's (evaluation) order -- ONE AST yield is one point. Native numbers
 *   its step's `case N` states in this order and the VM emits its
 *   GEN_YIELDs in it (the recorder below cross-checks both). A delegation
 *   `for` is NOT a point of its own on either backend: its body's yield is.
 *   A yield is never inside a `defer`/`errdefer` body (a parse error since
 *   DEC-568-10), so every point is in walk order on both
 *   backends.
 * - LIVE SET at each point: (a) every param / local possibly READ after the
 *   resume before it is written again -- a backward liveness over the
 *   checked body (loops to a fixpoint; `break`/`continue`/`return`/`fail`/
 *   `!` edges read the defers the exit plan says they run; a block's fall-
 *   through reads its own defers); (b) PLUS every read of a `defer` /
 *   `errdefer` ARMED at the point (the chain plan_walk.h hands over): the
 *   close edge of an abandoned instance runs them (S4), so they
 *   are live from the moment they are armed even where every ordinary exit
 *   rewrote the local first; (c) the iteration state of every enclosing
 *   loop: a non-lazy `for`'s CURSOR (VM: the `[iterable, idx]` operand pair;
 *   native: `velo__gidx` / `velo__gstop` AND, for a range, the loop
 *   variable itself, a C local the advance reads that no LOCAL entry
 *   carries -- S2 must persist it with the cursor) and a delegation
 *   `for`'s inner instance HANDLE (VM: the operand-stack instance; native:
 *   `velo__d<i>`) -- plus, as LOCALs, what native's step re-reads every
 *   pass: an indexed loop's iterable (`for x in xs` re-reads `xs` at each
 *   head; the VM holds it on its operand stack, a deliberate excess over
 *   the VM) and a range's step (at each advance); (d) the COMPILER-HIDDEN
 *   VM slots that survive: the GEN_SLOT handle copy of an enclosing
 *   lazy level some `!` edge frees, and the SCOPE_MARK slot of an enclosing
 *   loop that rewinds (an iteration or instance scope). A
 *   `match` subject temp is never live at a point (every read of it is an
 *   arm test, before the arm's body; a yield is a statement), nor is any
 *   other expression temp.
 * - STORAGE of each lazily-pulled instance (a SITE: a lazy `for` of the
 *   body): the VM's is always `heap` (its record); native's is `arena` for a
 *   delegation (a lazy `for` whose body holds a resume point: an arena cell
 *   the step allocates), `stack` for any other lazy `for` (a C block local)
 *   and `async-frame` for a lazy `for` of a task body that parks inside the
 *   loop (F9, the task frame holds the instance's handle -- a
 *   cell of the task's arena -- across the park; emit_async_lazy_for). A
 *   generator's EAGER collect form lowers every lazy `for` of its body as
 *   `stack`.
 * - CLOSE row at each point (DEC-568-1 (b)): what abandoning
 *   the instance while it is suspended there runs, in the order a bare
 *   `return` written at that yield would -- every enclosing delegation's
 *   inner instance, innermost first (INNER; @c owes when its generator owes
 *   a close of its own), then the defers AND errdefers armed there, LIFO.
 *   With it the plan's @c owes_close, the ONE verdict
 *   (velo_lang_gen_owes_close) the exit plan's GEN_CLOSE rows, the VM's
 *   chunk flag and native's close function are keyed on.
 *
 * - RESUME STATES of a TASK body: the coroutine
 *   twin of the RESUME POINTS -- every native resume state the task's
 *   run_fn takes during its body, numbered 1..N in the coroutine walker's
 *   order: each park the native backend suspends at (the cancel plan's own
 *   census, waits.h's NATIVE mode -- no second classification), keyed as
 *   the cancel plan keys it; a `coop` loop's per-pass yield at the loop's
 *   ENTRY (its state is the loop top, taken before its body's); a direct
 *   `accept_tls` / `connect_tls` LABEL (no park, but a native resume
 *   label). The states taken after the body (an implicit owner's end
 *   drain, the cancel-join landings, the terminate-phase join) are no AST
 *   position and number on from N. One numbering for both native machines:
 *   a step's `case k` is RESUME POINT k, a run_fn's `_s<k>_label` RESUME
 *   STATE k.
 *
 * CONSUMERS. S2: native numbers its step's states from the RESUME POINTS
 * (and persists only the LIVE SET); S4: the CLOSE rows (the VM's close
 * landings, native's velo_gen_<g>___I___close); S6 the VM record.
 *
 * READERS (keep this list exact -- CLAUDE.md's named-predicate rule):
 *   - gen_plan.c  velo_lang_gen_plan_trace (`--dump-gen-plan`, main_lang.c)
 *   - codegen_gen_trace.c / compiler.c  the NAME row
 *     (velo_lang_gen_plan_decl_name: --trace-gen's `<decl>`)
 *   - codegen_async_gen.c  emit_native_gen_machinery builds the plan of
 *     every lazily-pulled generator; emit_gen_branch's YIELD arm numbers
 *     its state from the RESUME POINTS, and gen_point_keeps reads the LIVE
 *     SET into what each state persists / restores / poisons and the state
 *     struct's members
 *   - codegen_async_run.c emit_native_async_run builds every async task's plan;
 *     codegen_async_domain.c's cg_resume_state numbers every resume label
 *     of the coroutine walker from its RESUME STATES row and fails the
 *     emission on a state taken out of order
 *   - compiler.c  compile_gen_close_landings: a generator that owes a close
 *     compiles each point's CLOSE row (its defers; the INNER entries are
 *     vm_gen.inc's gen_close pool walk) into a landing keyed on the GEN_YIELD's
 *     resume pc
 *   - codegen_async_gen.c  emit_gen_close_fn: `velo_gen_<g>___I___close`, one
 *     `case` per point with a CLOSE row
 *   - tests/unit/test_lang_gen_plan.c (the shape table) and
 *     tests/unit/gen_plan_xcheck.c (linked into test_lang_exit_plan: the
 *     cross-check of every point, live set and site against BOTH backends'
 *     recorded lowering, over the corpus; natively each point must persist
 *     EXACTLY its set; since S4 the VM liveness after a GEN_YIELD includes
 *     its close landing's, the armed-defer rule's bytecode witness)
 *   - compiler.c / codegen_async_gen.c / codegen_stmt.c  the Debug-only
 *     recorder notes (VELO_LANG_GEN_REC_*): they WRITE to the recorder
 */
#ifndef VELO_LANG_GEN_PLAN_H
#define VELO_LANG_GEN_PLAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/lang/ast.h"
#include "velo/types.h"

struct velo_chunk;

/** The longest NAME row, terminator included (a longer name is cut). */
#define VELO_LANG_GEN_NAME_MAX 160

/** Where an instance lives. */
typedef enum velo_lang_gen_storage {
    /** VM: a heap record per instance (`velo_lang_gen_t`). */
    VELO_LANG_GEN_STORAGE_HEAP,
    /** Native: a C block local of the consuming loop. */
    VELO_LANG_GEN_STORAGE_STACK,
    /** Native: an arena cell a delegating step allocates. */
    VELO_LANG_GEN_STORAGE_ARENA,
    /** Native: the parking consumer's task frame (F9): the
     * frame holds the handle of an instance allocated in the task's arena. */
    VELO_LANG_GEN_STORAGE_ASYNC_FRAME,
    VELO_LANG_GEN_STORAGE_COUNT
} velo_lang_gen_storage_t;

/** What one live-set entry is. */
typedef enum velo_lang_gen_live_kind {
    /** A param or local, by name (@c name / @c name_len). */
    VELO_LANG_GEN_LIVE_LOCAL,
    /** A non-lazy enclosing `for`'s iteration state (@c node the FOR). */
    VELO_LANG_GEN_LIVE_CURSOR,
    /** An enclosing delegation's inner instance (@c node the FOR). */
    VELO_LANG_GEN_LIVE_HANDLE,
    /** VM: the hidden copy of that handle (@c node the FOR). */
    VELO_LANG_GEN_LIVE_GEN_SLOT,
    /** VM: an enclosing rewinding loop's scope-mark slot (@c node the
     * FOR / WHILE). */
    VELO_LANG_GEN_LIVE_SCOPE_MARK,
    VELO_LANG_GEN_LIVE_KIND_COUNT
} velo_lang_gen_live_kind_t;

/** One live-set entry. */
typedef struct velo_lang_gen_live {
    /** Selects what @c name and @c node hold (the enumerators say). */
    velo_lang_gen_live_kind_t kind;
    /** LOCAL: the name (borrowed from the AST); NULL otherwise. */
    const char *name;
    uint32_t name_len;
    /** Hidden kinds: the loop; NULL for a LOCAL. */
    const velo_ast_node_t *node;
} velo_lang_gen_live_t;

/** What one CLOSE obligation of a resume point does. */
typedef enum velo_lang_gen_close_kind {
    /** End an enclosing delegation's inner instance (@c node the lazy FOR):
     * close it first when @c owes, then free it -- innermost first. */
    VELO_LANG_GEN_CLOSE_INNER,
    /** Run an armed `defer:` body (@c node the DEFER). */
    VELO_LANG_GEN_CLOSE_DEFER,
    /** Run an armed `errdefer:` body (@c node the DEFER): abandonment is a
     * did-not-complete exit (DEC-568-1 (b) (i)). */
    VELO_LANG_GEN_CLOSE_ERRDEFER,
    VELO_LANG_GEN_CLOSE_KIND_COUNT
} velo_lang_gen_close_kind_t;

/** One close obligation. */
typedef struct velo_lang_gen_close {
    /** Which cleanup this is (the run order is the row's, not the kind's). */
    velo_lang_gen_close_kind_t kind;
    /** Borrowed from the AST: the lazy FOR for INNER, the DEFER for DEFER and
     * ERRDEFER. */
    const velo_ast_node_t *node;
    /** INNER: the inner instance's generator owes a close of its own
     * (@ref velo_lang_gen_owes_close); false for the other kinds. */
    bool owes;
} velo_lang_gen_close_t;

/** One resume point. */
typedef struct velo_lang_gen_point {
    /** The YIELD. */
    const velo_ast_node_t *node;
    /** 1..N in walk order: native's state number, the VM's emission order. */
    uint32_t ordinal;
    /** The enclosing loops, outermost first: @c nloops entries of the
     * plan's @c loops from @c loops_first. */
    uint32_t loops_first;
    uint32_t nloops;
    /** The live set: @c nlive entries of the plan's @c live from
     * @c live_first -- the locals first (params, then first-binding order),
     * then the hidden entries, loop by loop, outermost first. */
    uint32_t live_first;
    uint32_t nlive;
    /** The CLOSE row: what abandoning the instance while it
     * is suspended here runs, in run order -- @c nclose entries of the
     * plan's @c close from @c close_first: every enclosing delegation's
     * inner instance, innermost first (INNER), then the defers and
     * errdefers armed here, LIFO. */
    uint32_t close_first;
    uint32_t nclose;
} velo_lang_gen_point_t;

/** One lazily-pulled instance of the body (a lazy `for`). */
typedef struct velo_lang_gen_site {
    /** The FOR. */
    const velo_ast_node_t *node;
    /** The generator it pulls (escape.c's velo_lang_for_lazy_pull_lowered). */
    const velo_ast_node_t *callee;
    /** Always HEAP. */
    velo_lang_gen_storage_t vm;
    /** STACK, ARENA or ASYNC_FRAME (above). */
    velo_lang_gen_storage_t native;
} velo_lang_gen_site_t;

/** What a coroutine RESUME STATE is. */
typedef enum velo_lang_gen_state_kind {
    /** A park the native task suspends at (the cancel plan's key). */
    VELO_LANG_GEN_STATE_PARK,
    /** A `coop` loop's per-pass yield (@c node the loop's BODY): its state
     * is the loop's TOP, numbered before the body's. */
    VELO_LANG_GEN_STATE_COOP,
    /** A direct `accept_tls` / `connect_tls` (the CALL): a resume LABEL
     * `user_state` never holds. */
    VELO_LANG_GEN_STATE_LABEL,
    VELO_LANG_GEN_STATE_KIND_COUNT
} velo_lang_gen_state_kind_t;

/** One coroutine resume state of a task body. */
typedef struct velo_lang_gen_state {
    /** Which kind of resume state this is; selects what @c node is. */
    velo_lang_gen_state_kind_t kind;
    /** The key the native walker looks it up by: the parking node and, for
     * a Domain join, the joined scope's depth (-1 otherwise) -- the cancel
     * plan's (node, joining_scope). */
    const velo_ast_node_t *node;
    int32_t joining_scope;
    /** 1..N: the native `user_state` / `_s<N>_label` number. */
    uint32_t ordinal;
} velo_lang_gen_state_t;

/** The generator plan of one task / method body. */
typedef struct velo_lang_gen_plan {
    /** The TASK_DECL (a generator, or any body holding a lazy pull). */
    const velo_ast_node_t *decl;
    /** The NAME row. */
    char name[VELO_LANG_GEN_NAME_MAX];
    /** @c decl->is_generator: only a generator has resume points. */
    bool is_generator;
    velo_lang_gen_point_t *points;
    size_t n_points;
    velo_lang_gen_live_t *live;
    size_t n_live;
    const velo_ast_node_t **loops;
    size_t n_loops;
    velo_lang_gen_site_t *sites;
    size_t n_sites;
    /** The points' close rows. */
    velo_lang_gen_close_t *close;
    size_t n_close;
    /** Abandoning an instance runs code at some point: a close row holds a
     * DEFER / ERRDEFER or an INNER that @c owes (equal to
     * @ref velo_lang_gen_owes_close of @c decl). */
    bool owes_close;
    /** THE RESUME STATES row of a task body (empty for a
     * generator, whose resume points are @c points). */
    velo_lang_gen_state_t *states;
    size_t n_states;
} velo_lang_gen_plan_t;

/**
 * @brief Build the generator plan of @p decl, a TASK_DECL with a body of
 * @p program.
 *
 * Call it while the RECORDING check's typeinfo is alive: it reads the
 * checker's stamps (`rtype` / `resolved_decl` tell a local read from a task
 * or type name, capture_plan.h's rule) and builds the exit plan of @p decl
 * (its loop table's lazy / rewind verdicts and its edges' defers). A body
 * that is no generator gets only its sites; a generator the check never
 * stamped (no @c rtype) gets every param and local at every point. The
 * plan holds only AST pointers.
 *
 * @return VELO_SUCCESS with @p *out set (release with
 * @ref velo_lang_gen_plan_destroy); VELO_ERROR_INVALID_ARGUMENT for a NULL
 * @p program / @p decl / @p out or a body-less decl;
 * VELO_ERROR_OUT_OF_MEMORY.
 */
velo_error_code_t velo_lang_gen_plan_create(const velo_ast_node_t *program,
                                            const velo_ast_node_t *decl,
                                            velo_lang_gen_plan_t **out);

/**
 * @brief Which local READS a filtered plan counts: true when
 * the IDENT @p ident (a read of a body local) keeps its name live.
 */
typedef bool (*velo_lang_gen_read_filter_t)(void *ctx,
                                            const velo_ast_node_t *ident);

/**
 * @brief @ref velo_lang_gen_plan_create whose liveness counts only the
 * local reads @p filter keeps (every binding still kills its name).
 *
 * NATIVE-ONLY, never the VM's plan: the C backend keeps one frame member
 * per (name, identity) a generator local is bound at, and asks one filtered
 * plan per member -- a filter keeping every read except the name's reads at
 * the OTHER identities -- for which points that member is live at, so the
 * step poisons a STALE member of a name the plan keeps (the member the
 * name has since dropped). A name's member is live exactly where a read
 * stamped at its identity is reachable without a re-binding. The points,
 * sites and close rows are the unfiltered plan's (the same walk). @p
 * filter NULL is @ref velo_lang_gen_plan_create.
 */
velo_error_code_t velo_lang_gen_plan_create_filtered(
    const velo_ast_node_t *program, const velo_ast_node_t *decl,
    velo_lang_gen_read_filter_t filter, void *ctx, velo_lang_gen_plan_t **out);

/** Release @p plan. NULL-safe. */
void velo_lang_gen_plan_destroy(velo_lang_gen_plan_t *plan);

/** The resume point keyed on YIELD @p node in @p plan, or NULL. */
const velo_lang_gen_point_t *
velo_lang_gen_plan_point(const velo_lang_gen_plan_t *plan,
                         const velo_ast_node_t *node);

/** The resume state keyed on (@p node, @p joining_scope) in @p plan, or
 * NULL. */
const velo_lang_gen_state_t *
velo_lang_gen_plan_state(const velo_lang_gen_plan_t *plan,
                         const velo_ast_node_t *node, int32_t joining_scope);

/** The site keyed on FOR @p node in @p plan, or NULL. */
const velo_lang_gen_site_t *
velo_lang_gen_plan_site(const velo_lang_gen_plan_t *plan,
                        const velo_ast_node_t *node);

/**
 * @brief THE NAME ROW: write @p decl's backend-neutral name into @p out
 * (@p cap bytes, always terminated; cut at @p cap). @p prog (may be NULL)
 * is searched for a struct owning @p decl as a method.
 */
void velo_lang_gen_plan_decl_name(const velo_ast_node_t *prog,
                                  const velo_ast_node_t *decl, char *out,
                                  size_t cap);

/**
 * @brief THE ABANDONMENT RULE (DEC-568-1 (b)): does
 * abandoning an instance of generator @p decl -- a consumer leaving its lazy
 * pull early -- ever run code? True when some resume point has a `defer` or
 * `errdefer` armed, or sits inside a delegation `for` whose inner generator
 * owes one -- REACHABILITY over the delegation graph, each generator walked
 * once per query (a cycle or a DAG adds nothing; linear, no depth cap).
 * False for a non-generator, a body-less decl, or a body the recording
 * check never stamped (no lazy pull lowers there); true on an allocation
 * failure (a close that runs nothing is harmless).
 *
 * The ONE copy of the verdict. READERS (keep this list exact):
 *   - exit_plan.c  a lazy loop's `closes` (the GEN_CLOSE before its
 *     GEN_FREE on every edge that leaves it)
 *   - gen_plan.c  the plan's @c owes_close and each INNER row's @c owes
 *   - compiler.c  the generator chunk's gen_owes_close (whether it builds
 *     the plan for its close landings; the VM closes a child instance of a
 *     closing instance by it)
 *   - codegen_stmt.c  lower_native_for: a lazy level's `gen_closes` (its
 *     exit edges call velo_gen_<g>___I___close)
 *   - codegen_async_gen.c  a delegation level's `gen_closes`; which
 *     generators get a `velo_gen_<g>___I___close` (through the plan's
 *     @c owes_close)
 */
bool velo_lang_gen_owes_close(const velo_ast_node_t *decl);

/** The stable id of @p s (`heap`, `stack`, `arena`, `async-frame`); never
 * NULL. */
const char *velo_lang_gen_storage_id(velo_lang_gen_storage_t s);

/** The stable id of @p k (`local`, `cursor`, `handle`, `gen-slot`,
 * `scope-mark`); never NULL. */
const char *velo_lang_gen_live_kind_id(velo_lang_gen_live_kind_t k);

/**
 * @brief `--dump-gen-plan`: print the plan of every MAIN-module generator,
 * task and struct/enum method with a body that is a generator or pulls one
 * lazily (generic templates skipped, their checked clones printed), in
 * declaration order. @p program must have been through the recording check.
 * Returns the number of plans printed, or (size_t)-1 on an allocation
 * failure.
 */
size_t velo_lang_gen_plan_trace(const velo_ast_node_t *program, FILE *out);

/* ------------------------------------------------ the S1 recorder --- */

/** @ref velo_lang_gen_rec_sink_t backend ids. */
#define VELO_LANG_GEN_REC_VM 0u
#define VELO_LANG_GEN_REC_NATIVE 1u

/** What a recorder event reports. */
typedef enum velo_lang_gen_rec_kind {
    /** A resume point lowered: @c node the YIELD, @c ordinal the native
     * state number / the VM's emission count in its chunk, @c pc the VM's
     * GEN_YIELD index (-1 natively), @c loops the lowering's own enclosing
     * loops, outermost first (the VM's loop stack; native's step-loop
     * contexts). */
    VELO_LANG_GEN_REC_POINT,
    /** A lazy pull's instance placed: @c node the FOR, @c storage where,
     * @c eager true inside a generator's eager collect form. */
    VELO_LANG_GEN_REC_SITE,
    /** Native: resume point @c ordinal persists C local @c name (gitea
     * exactly the point's live set, plus the loop variable of
     * each enclosing range `for`'s CURSOR). */
    VELO_LANG_GEN_REC_PERSIST,
    /** VM: anonymous local @c slot holds the GEN_SLOT copy of FOR
     * @c node's instance. */
    VELO_LANG_GEN_REC_HIDDEN,
    /** VM: @c decl's generator chunk is complete (@c chunk, valid only
     * during the call). */
    VELO_LANG_GEN_REC_CHUNK,
    /** Native: step loop FOR @c node re-reads local @c name every pass (an
     * indexed iterable at its head, a range's step at its advance) -- live
     * at every point inside the loop. */
    VELO_LANG_GEN_REC_REREAD,
} velo_lang_gen_rec_kind_t;

/** One recorder event (fields per @ref velo_lang_gen_rec_kind_t). */
typedef struct velo_lang_gen_rec_event {
    /** What the event reports; selects which of the fields below are set. */
    velo_lang_gen_rec_kind_t kind;
    /** The announcing backend: VELO_LANG_GEN_REC_VM or
     * VELO_LANG_GEN_REC_NATIVE. */
    unsigned backend;
    /** The body being lowered. */
    const velo_ast_node_t *decl;
    const velo_ast_node_t *node;
    uint32_t ordinal;
    int32_t pc;
    const velo_ast_node_t *const *loops;
    uint32_t nloops;
    velo_lang_gen_storage_t storage;
    bool eager;
    int32_t slot;
    const char *name;
    uint32_t name_len;
    const struct velo_chunk *chunk;
} velo_lang_gen_rec_event_t;

/**
 * THE CROSS-CHECK RECORDER (S1; Debug builds only), the exit plan's S0
 * pattern: both backends announce what they LOWER -- each resume point they
 * number or emit, each instance they place, native's persisted members, the
 * VM's hidden handle copies and its finished generator chunk (the test reads
 * the bytecode's own liveness off it). Installed only by a test; with none
 * installed a note costs a NULL test, and in a Release build the backends'
 * notes compile to nothing.
 */
typedef struct velo_lang_gen_rec_sink {
    /** Called for every event while installed; a NULL @c note is skipped. The
     * event and its @c loops, @c name and @c chunk are valid only during the
     * call; @c decl and @c node are AST nodes that outlive it. */
    void (*note)(void *ctx, const velo_lang_gen_rec_event_t *ev);
    /** Handed back to @c note unchanged; owned by the installer. */
    void *ctx;
} velo_lang_gen_rec_sink_t;

/** Install @p sink (NULL uninstalls). Single-threaded use: a test. */
void velo_lang_gen_rec_install(const velo_lang_gen_rec_sink_t *sink);

/** True while a sink is installed (a backend skips building an event). */
bool velo_lang_gen_rec_active(void);

/** A backend's note (no-op with no sink, or a NULL @p ev). */
void velo_lang_gen_rec_note(const velo_lang_gen_rec_event_t *ev);

/** A backend's guard around building an event: the sink's state in a Debug
 * build, a constant false (the note is dead code) in a Release build. */
#ifndef NDEBUG
#define VELO_LANG_GEN_REC_ON() velo_lang_gen_rec_active()
#else
#define VELO_LANG_GEN_REC_ON() false
#endif

#endif /* VELO_LANG_GEN_PLAN_H */
