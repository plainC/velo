/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file escape_internal.h
 * @brief The scoped-pool escape predicate's private seam (escape.c and the
 *        escape_*.c files).
 *
 * The walk state these files share (a value's class, a frame's name table,
 * the predicate's context) and the functions that cross between the class
 * and check walks (escape.c) and the binder fixpoint and iteration-freshness
 * dataflow (escape_flow.c). The predicate's contract is escape.h's.
 */

#ifndef VELO_LANG_ESCAPE_INTERNAL_H
#define VELO_LANG_ESCAPE_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/ast_bind.h" /* velo_bind_result_t */
#include "velo/lang/escape.h"
#include "velo/lang/type.h"
#include "velo/lang/waits.h"

typedef unsigned cls_t;
#define CLS_FRESH 1u
#define CLS_OUTER 2u
/* A value minted in the scope whose INTERIOR may reach mutable storage that
 * existed before the mark (an OUTER value implies it). Read only in DEEP
 * mode (escape.c's file comment). */
#define CLS_REACH 4u
#define CLS_MIXED (CLS_FRESH | CLS_OUTER)

typedef struct nm {
    const char *text;
    uint32_t len;
    cls_t cls;       /* the join of every write's class (a local name) */
    bool local;      /* scope frame: iteration-fresh; callee frame: always */
    bool carried;    /* scope frame: may be copied across the rewind */
    bool carry_used; /* ... and the region writes it a value minted there */
    /* scope frame: every read in the region definitely assigned earlier in
     * the pass (iteration-fresh but for reads outside the region) */
    bool pass_fresh;
    /* scope frame: a CARRIED FUTURE (escape_carry.c): its reads in the
     * region see only what the pass wrote it, so they take its class */
    bool fut;
} nm_t;

/* A memo of decl_binds_name answers for one frame's decl. The
 * question walks the decl's whole body, and the fixpoint (fix_pass) asks it
 * again for every IDENT-callee call on every pass, which made it the single
 * hottest part of the bytecode compile. The answer depends only on (decl,
 * name), and a frame's decl never changes, so a hit is exact. Small and
 * round-robin: a body calls few distinct bare names. */
#define BIND_MEMO_LEN 16

typedef struct bind_memo {
    struct {
        const char *text;
        uint32_t len;
        bool binds;
    } e[BIND_MEMO_LEN];
    unsigned n;    /* filled entries (<= BIND_MEMO_LEN) */
    unsigned next; /* the next slot to replace once full */
} bind_memo_t;

struct ctx;

typedef struct frame {
    struct ctx *ctx;             /* the predicate's walk (return classes) */
    bool deep;                   /* DEEP mode: a deep-fresh value's interior
                                  * is fresh (escape_elem_of) */
    const velo_ast_node_t *decl; /* the TASK_DECL (or struct, for an
                                  * invariant) whose body is walked */
    bind_memo_t *memo;           /* decl_binds_name answers; NULL = none */
    bool scope;                  /* the ROOT frame: the scope's own task */
    nm_t *names;
    size_t n;
    size_t cap;
    cls_t subject;                /* the enclosing match subject's class */
    const velo_ast_node_t *match; /* that match (escape_arm_subject_cls) */
    const velo_ast_node_t **seen;
    int nseen;
    /* A callee frame's DESTINATION parameters (MM v4 slice C): bit i is set
     * when parameter i is `mut` and its argument is the scope's root local,
     * or a caller frame's destination parameter, and the callee's body does
     * not rebind it (escape_frame_lldest), so a long-lived store through it
     * keeps into the scope's region (escape_region.c's
     * escape_store_long_lived). Nonzero only in a per-call task's frame of
     * an ITERATION scope's walk. */
    uint16_t lldest;
    /* A callee frame's CARRIED RECEIVER: the scope's root local whose
     * carried fields this frame's parameter @c crecv_param (a method's
     * `self`) reaches (escape_carry.c's confined callees), or NULL. That
     * parameter's `p.f` is then the carried `crecv.f`. */
    const char *crecv;
    uint32_t crecv_len;
    int crecv_param;
    /* ... through these intermediate fields of it (a CARRIED PATH: the
     * parameter is `crecv.p1. ... .pk`, field indexes root outward) */
    int32_t crecv_path[VELO_LANG_CARRY_PATH_MAX];
    unsigned crecv_npath;
} frame_t;

/* The interprocedural walk budget per predicate call: a callee body walked
 * this many times escapes BUDGET rather than letting an adversarial call
 * graph make the proof expensive. */
#define ESCAPE_WALK_BUDGET 16384

/* One callee frame the walk is inside, and the classes it was entered with
 * (the cycle rule, escape_callee.c's cycle_covered). */
typedef struct active {
    const velo_ast_node_t *decl;
    const cls_t *pcls;
    size_t npcls;
    /* The classes a recursive call into this frame needed that @c pcls did
     * not cover, joined into a copy of @c pcls (escape_callee.c's callee_body
     * walks the frame again with them), or NULL for a frame walked only once (a
     * CALL scope's root). @c want_at is the first such call, in the body
     * of @c want_in. */
    cls_t *want;
    const velo_ast_node_t *want_at;
    const velo_ast_node_t *want_in;
    /* The destinations the call into the frame brought (escape_call_lldest,
     * before escape_frame_lldest drops the rebound ones): a call cycling back
     * into it is covered only when it names each of them too. */
    uint16_t lldest;
    /* The frame's carried receiver (frame_t's @c crecv, @c crecv_param): a
     * call cycling back into it is covered only when it binds the same one
     * to the same parameter. */
    const char *crecv;
    uint32_t crecv_len;
    int crecv_param;
    int32_t crecv_path[VELO_LANG_CARRY_PATH_MAX];
    unsigned crecv_npath;
} active_t;

/* How many times a callee frame is walked before a recursive call whose
 * classes keep widening its parameters is refused (escape_callee.c's
 * callee_body). Each round adds a bit to a parameter, so a group needs at
 * most bits x parameters + 1. */
#define ESCAPE_CYCLE_ROUNDS 8

/* The return class of a user task in DEEP mode (escape_flow.c's
 * escape_returns_cls), memoised per declaration and the classes a call binds
 * its parameters to; a slot still being computed answers its approximation
 * so far. */
#define RET_MEMO_LEN 256
/* A memo key packs three class bits a parameter, for a task of at most
 * RET_KEY_PARAMS parameters; RET_KEY_ANY binds every parameter MIXED|REACH. */
#define RET_KEY_PARAMS 16u
#define RET_KEY_ANY UINT64_MAX

typedef struct ret_memo {
    const velo_ast_node_t *decl;
    uint64_t key;
    cls_t cls;
    /* @c cls is final. A slot neither done nor busy is STALE: it read an
     * unfinished answer; it is reused in epoch @c gen and joined again
     * after. */
    bool done;
    /* Being computed, at nesting depth @c depth: a recursive query reads
     * @c cls, the approximation so far (escape_flow.c's escape_returns_cls). */
    bool busy;
    unsigned depth;
    unsigned gen;
} ret_memo_t;

/* How many callees ctx_t's per-call memo holds. */
#define ESCAPE_LL_CALL_MEMO 8

/* How many candidate names and fields one scope's walk tracks: more than
 * it carries, since a candidate the region only writes values from before
 * the mark is never copied (escape_collect_carried counts the used ones
 * against VELO_LANG_SCOPE_MAX_CARRY). */
#define ESCAPE_CARRY_CAND_MAX (2 * VELO_LANG_SCOPE_MAX_CARRY)

typedef struct ctx {
    const velo_ast_node_t *prog;
    const velo_ast_node_t *task;
    const velo_ast_node_t *scope;
    velo_lang_scope_kind_t kind;
    velo_lang_escape_why_t why;
    unsigned budget;
    /* escape_returns_cls's epoch, bumped whenever an answer grows, and its
     * own budget of joins (ESCAPE_WALK_BUDGET), apart from the walk's. */
    unsigned ret_gen;
    unsigned ret_budget;
    /* Every user dunder method in the program, collected once. */
    const velo_ast_node_t **dunders;
    size_t ndunders;
    bool dunders_done;
    /* The callee frames on the walk's path, outermost first. */
    active_t active[VELO_LANG_ESCAPE_MAX_DEPTH + 1];
    size_t nactive;
    /* This walk is in DEEP mode (every frame copies it). */
    bool deep;
    /* The scope rewinds at most once per activation (escape_carry.c's
     * scope_rewinds_once), set by escape_mark_carried. */
    bool rewinds_once;
    /* More candidates than ESCAPE_CARRY_CAND_MAX, or more of them used
     * than VELO_LANG_SCOPE_MAX_CARRY: the scope refuses (carry-cap). */
    bool carry_over;
    /* DEEP mode found a store that puts a value reaching outer storage into
     * a container: the predicate re-runs without DEEP mode. */
    bool deep_broken;
    /* Where the scope's CARRIED bindings go, or NULL when the caller copies
     * none (escape.h's velo_lang_scope_value_escapes_carrying). */
    velo_lang_scope_carries_t *carries;
    /* The candidate CARRIED FIELDS (escape_carry.c): a `str` / `bytes` field
     * of an unaliased struct local, as one ATTR store target of it (in the
     * scope, or a confined method's `self.f`), and the local's name. */
    const velo_ast_node_t *cfield[ESCAPE_CARRY_CAND_MAX];
    const char *cfield_root[ESCAPE_CARRY_CAND_MAX];
    uint32_t cfield_root_len[ESCAPE_CARRY_CAND_MAX];
    /* a CARRIED PATH FIELD's intermediate fields, root outward (ATTR
     * nodes naming each), and the root's binding type */
    const velo_ast_node_t
        *cfield_path[ESCAPE_CARRY_CAND_MAX][VELO_LANG_CARRY_PATH_MAX];
    unsigned cfield_npath[ESCAPE_CARRY_CAND_MAX];
    const velo_lang_type_t *cfield_root_type[ESCAPE_CARRY_CAND_MAX];
    /* How many names and fields mark_carried let carry this walk. */
    unsigned ncarry_cand;
    unsigned ncfields;
    /* ... and which of the fields the region stores. */
    bool cfield_used[ESCAPE_CARRY_CAND_MAX];
    ret_memo_t rets[RET_MEMO_LEN];
    size_t nrets;
    /* escape_returns_cls's nesting depth, and the lowest depth of a busy
     * answer the computation in progress read (UINT_MAX: none, 0: a stale
     * one). */
    unsigned ret_depth;
    unsigned ret_low;
    /* How deep escape.c's ctor_default_reaches is in nested defaults. */
    unsigned default_depth;
    /* The task's long-lived region (velo_lang_task_ll_region), plus one:
     * 0 not asked yet. Asked once, at the first long-lived store. */
    unsigned char ll_region;
    /* The callees asked whether a call can name them destinations (a
     * per-call task that cannot park), with the answer: a small round-robin
     * memo, as the question builds the callee's cancel plan. */
    struct {
        const velo_ast_node_t *decl;
        bool per_call;
    } ll_calls[ESCAPE_LL_CALL_MEMO];
    unsigned n_ll_calls;
    /* The park census user_call asks whether a call is a hidden spawn
     * natively, made at its first ask and kept across the predicate's
     * passes; NULL until then. */
    velo_lang_waits_t *waits;
} ctx_t;

/* Defined in escape.c. */
bool escape_t_word(const velo_lang_type_t *t);
bool escape_t_text(const velo_lang_type_t *t);
cls_t escape_elem_of(const frame_t *f, cls_t c);
/* The class the class fixpoint binds a match arm's top-level pattern @p pat
 * to, @p subj the whole subject's class: an ok capture over a fallible user
 * call binds the ok half alone (the checker's ok-arm rule,
 * docs/lang/error-model.md, and each backend's ok test before such an arm:
 * the VM's emit_eu_is_ok_test, native lower_eu_match_arm), every other
 * pattern @p subj. */
cls_t escape_arm_subject_cls(const frame_t *f, const velo_ast_node_t *match,
                             const velo_ast_node_t *pat, cls_t subj);
nm_t *escape_nm_find(const frame_t *f, const char *t, uint32_t l);
bool escape_nm_add(frame_t *f, const char *t, uint32_t l, bool local,
                   cls_t cls);
ptrdiff_t escape_nm_index(const frame_t *f, const char *t, uint32_t l);
bool escape_pattern_binds(const velo_ast_node_t *p);
cls_t escape_ecls(const frame_t *f, const velo_ast_node_t *n);
cls_t escape_loop_var_cls(const ctx_t *c, const frame_t *f,
                          const velo_ast_node_t *forn);
cls_t escape_comp_var_cls(const frame_t *f, const velo_ast_node_t *comp);

/* Defined in escape.c: record refusal @p r at @p n in @p f (the first one
 * stands) and answer true. */
bool escape_refuse(ctx_t *c, const frame_t *f, velo_lang_escape_reason_t r,
                   const velo_ast_node_t *n);
/* Defined in escape.c: walk block @p b of frame @p f; true on a refusal. */
bool escape_chk_block(ctx_t *c, frame_t *f, const velo_ast_node_t *b);
/* Defined in escape_callee.c: walk user callee @p d's body as a callee frame
 * whose parameters carry @p pcls, under the shared interprocedural
 * discipline; true on a refusal. */
bool escape_walk_callee(ctx_t *c, frame_t *f, const velo_ast_node_t *call,
                        const velo_ast_node_t *d, const cls_t *pcls,
                        size_t npcls, uint16_t lldest);
/* Defined in escape_callee.c: THE classes call @p n from frame @p f binds
 * user task/method @p d's parameters to, in @p d's parameter order, from its
 * bound arguments @p res (@p recv, the method receiver, first; a default
 * classed in the callee's scope; a packed `*args` / `**kwargs` FRESH|REACH),
 * with CLS_FRESH added to each a hidden spawn copies
 * (velo_lang_hidden_spawn_binds_fresh). Returns how many; @p pcls holds
 * VELO_AST_BIND_MAX + 3. Both the callee walk (escape.c's user_call) and a
 * call's DEEP return class (escape_ecls) read it. */
size_t escape_call_param_cls(ctx_t *c, const frame_t *f,
                             const velo_ast_node_t *n, const velo_ast_node_t *d,
                             const velo_ast_node_t *recv,
                             const velo_bind_result_t *res, cls_t *pcls);

/* Defined in escape_carry.c. */
void escape_mark_carried(ctx_t *c, frame_t *f);
bool escape_collect_carried(ctx_t *c, const frame_t *f);
int escape_field_carried(const ctx_t *c, const frame_t *f,
                         const velo_ast_node_t *attr);
/* The carried receiver a callee frame entered through call @p call into
 * @p d binds (frame_t's @c crecv), the parameter it binds it to
 * (@c crecv_param) and the carried path's fields from the root to that
 * parameter (@p path, @p npath; frame_t's @c crecv_path): a scope's carried
 * root, or a leading part of a carried path, the call binds to one
 * parameter, or the caller frame's own carried parameter (or a path from
 * it) passed on; *name NULL for any other call. */
void escape_carry_recv(const ctx_t *c, const frame_t *f,
                       const velo_ast_node_t *call, const velo_ast_node_t *d,
                       const char **name, uint32_t *len, int *param,
                       int32_t *path, unsigned *npath);
/* Frame @p f's parameter bound to its carried receiver, or NULL. */
const velo_ast_node_t *escape_crecv_param(const frame_t *f);
/* Does @p e name a root whose fields the scope carries, or an intermediate
 * of a carried path: in the scope's own frame a carried field's root local
 * (or `root.p1. ... .pi` along its path), in a callee frame its carried
 * parameter (or a path from it)? */
bool escape_names_carried_root(const ctx_t *c, const frame_t *f,
                               const velo_ast_node_t *e);

/* Defined in escape_region.c: is @p e an IDENT naming a plain local of
 * @p task's body (a `mut` parameter too, with @p allow_param) that no loop
 * or lambda binds? */
bool escape_root_local(const velo_ast_node_t *task, const velo_ast_node_t *e,
                       bool allow_param);

/* Defined in escape_region.c: does the walk admit store @p n (an ASSIGN or
 * a builtin `append` / `add` CALL into an outer container) because both
 * backends copy what it stores into the task's long-lived region? */
bool escape_store_long_lived(ctx_t *c, const frame_t *f,
                             const velo_ast_node_t *n);

/* Defined in escape_region.c: the destination parameters (frame_t's
 * @c lldest) of call @p n from frame @p f into callee @p d: none unless
 * @p d is the call's own callee (velo_lang_ll_call_args), so a dispatch's
 * targets are named none. */
uint16_t escape_call_lldest(ctx_t *c, const frame_t *f,
                            const velo_ast_node_t *n, const velo_ast_node_t *d);

/* Defined in escape_region.c: destinations @p lldest of a call into callee
 * @p d less each parameter its body rebinds (a store through a rebound one
 * does not reach the caller's argument): a callee frame's own @c lldest. */
uint16_t escape_frame_lldest(const velo_ast_node_t *d, uint16_t lldest);

/* Defined in escape_flow.c. */
bool escape_collect_binders(frame_t *f, const velo_ast_node_t *n, bool local);
bool escape_join_name(frame_t *f, const char *t, uint32_t l, cls_t v);
void escape_fix_classes(const ctx_t *c, frame_t *f,
                        const velo_ast_node_t *root);
void escape_da_reads(const frame_t *f, const velo_ast_node_t *n,
                     const bool *cov);
void escape_cov_set(const frame_t *f, bool *cov, const char *t, uint32_t l);
void escape_da_block(const frame_t *f, const velo_ast_node_t *b, bool *cov);
/* The generator declaration a `for` iterable lazily pulls, or NULL (escape.c;
 * the wide rule: read by the predicate and the trace's instance rows). */
const velo_ast_node_t *escape_lazy_pull_decl(const velo_ast_node_t *it);
void escape_outside_reads(frame_t *f, const velo_ast_node_t *n,
                          const velo_ast_node_t *skip,
                          const velo_ast_node_t *skip2);
/* DEEP mode's class of a call to user task @p d whose parameters the call
 * binds to @p pcls (escape_call_param_cls), or to MIXED|REACH each when
 * @p pcls is NULL. */
cls_t escape_returns_cls(ctx_t *c, const velo_ast_node_t *d, const cls_t *pcls,
                         size_t npcls);
/* Is call @p n a hidden spawn natively (escape_spawn.c)? */
bool escape_call_hides_spawn(ctx_t *c, const velo_ast_node_t *n);

/* What a builtin or method name does to its arguments (escape_builtins.c's
 * closed whitelist). */
enum {
    BI_READ = 1u << 0,    /* reads its arguments only */
    BI_MUTATES = 1u << 2, /* changes argument 0 (stores into / grows it,
                           * unless BI_SHRINKS) */
    BI_SEND = 1u << 3,    /* a channel send: argument 1 crosses */
    /* runs no user code, so no implicit dunder runs on its arguments */
    BI_NO_USER_CODE = 1u << 4,
    /* only removes from argument 0 and never grows it (with BI_MUTATES,
     * whose receiver and argument tests it overrides): it keeps nothing of
     * the pass, so an outer receiver is no escape. Sound only while neither
     * backend allocates into the receiver: natively none of the five takes
     * an arena, and the VM's copy-on-write of a foreign receiver never
     * copies, since every VM entry binds owned values (a spawn's and a
     * macro run's arguments are copied in). */
    BI_SHRINKS = 1u << 5,
};

/* The flags of the builtin named t[0..l); *known is false for a name the
 * whitelist does not list. */
unsigned escape_builtin_flags(const char *t, uint32_t l, bool *known);

#endif /* VELO_LANG_ESCAPE_INTERNAL_H */
