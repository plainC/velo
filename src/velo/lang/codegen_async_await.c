/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_async_await.c
 * @brief C backend, async lowering: the await park emitters.
 *
 * The await park: the prologue, the region read of a by-ref result, the
 * discard / into / named / inline / compound / expression forms and the
 * sync-call hoist, plus the per-iteration future recycle census they share.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h> /* snprintf (label suffixes) */
#include <string.h>

#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h" /* program_has_refusal_capable */
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/faultmsg.h" /* fault rows baked into emitted literals */
#include "velo/lang/mangle.h"   /* VELO_MANGLE_JOINT_INTERNAL */
#include "velo/lang/token.h"

/* ---- Per-iteration future reclaim (the future-slot recycle) -------------- */

typedef struct {
    const char *nm;
    uint32_t nl;
    int n;
} name_idents_q_t;

static velo_ast_visit_t
count_name_idents_visit(const velo_ast_node_t *node, void *ctx)
{
    name_idents_q_t *q = ctx;
    if (node->kind == VELO_AST_IDENT && node->text_len == q->nl &&
        node->text != NULL && memcmp(node->text, q->nm, q->nl) == 0) {
        q->n++;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Counts every IDENT spelled (nm,nl) in @p node's subtree. Over-approximates
 * uses (a same-spelled field name or shadow counts too) — over-counting only
 * DECLINES a recycle, never admits one. */
static int
count_name_idents(const velo_ast_node_t *node, const char *nm, uint32_t nl)
{
    name_idents_q_t q = {nm, nl, 0};
    (void)velo_ast_visit(node, count_name_idents_visit, &q);
    return q.n;
}

/* The accounted-occurrence census for ONE future binding: how many times
 * (nm,nl) appears as a spawn-bind LHS (@p mints) and as the operand of a
 * plain await in a binding statement — LET/ASSIGN, including the compound
 * form (@p awaits). Mentions inside a SELECT are never accounted: a
 * select-multiplexed future must stay pooled under it. */
typedef struct {
    const char *nm;
    uint32_t nl;
    int *mints;
    int *awaits;
} future_slot_census_q_t;

static velo_ast_visit_t
future_slot_census_visit(const velo_ast_node_t *node, void *ctx)
{
    const char *nm = ((future_slot_census_q_t *)ctx)->nm;
    uint32_t nl = ((future_slot_census_q_t *)ctx)->nl;
    int *mints = ((future_slot_census_q_t *)ctx)->mints;
    int *awaits = ((future_slot_census_q_t *)ctx)->awaits;
    if (node->kind == VELO_AST_SELECT) {
        return VELO_AST_VISIT_SKIP;
    }
    if (node->kind == VELO_AST_LET || node->kind == VELO_AST_ASSIGN) {
        if (node->a != NULL && node->a->kind == VELO_AST_IDENT &&
            node->a->text_len == nl && node->a->text != NULL &&
            memcmp(node->a->text, nm, nl) == 0 && node->b != NULL &&
            node->b->kind == VELO_AST_SPAWN) {
            (*mints)++;
        }
        if (node->b != NULL && node->b->kind == VELO_AST_AWAIT &&
            node->b->a != NULL && node->b->a->kind == VELO_AST_IDENT &&
            node->b->a->text_len == nl && node->b->a->text != NULL &&
            memcmp(node->b->a->text, nm, nl) == 0) {
            (*awaits)++;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static void
future_slot_census(const velo_ast_node_t *node, const char *nm, uint32_t nl,
                   int *mints, int *awaits)
{
    future_slot_census_q_t q = {nm, nl, mints, awaits};
    (void)velo_ast_visit(node, future_slot_census_visit, &q);
}

typedef struct {
    const char *nm;
    uint32_t nl;
    bool paired;
} awaits_paired_q_t;

static velo_ast_visit_t
future_awaits_mint_paired_visit(const velo_ast_node_t *node, void *ctx)
{
    awaits_paired_q_t *q = ctx;
    const char *nm = q->nm;
    uint32_t nl = q->nl;
    if (node->kind == VELO_AST_SELECT) {
        /* Select subtrees are already fatal to eligibility through the
         * mention-count mismatch; skip, matching future_slot_census. */
        return VELO_AST_VISIT_SKIP;
    }
    bool minted = false;
    for (size_t i = 0; i < node->items.count; i++) {
        const velo_ast_node_t *st = node->items.items[i];
        if (st == NULL ||
            (st->kind != VELO_AST_LET && st->kind != VELO_AST_ASSIGN) ||
            st->b == NULL) {
            continue;
        }
        if (st->a != NULL && st->a->kind == VELO_AST_IDENT &&
            st->a->text_len == nl && st->a->text != NULL &&
            memcmp(st->a->text, nm, nl) == 0 && st->b->kind == VELO_AST_SPAWN) {
            minted = true;
        }
        if (st->b->kind == VELO_AST_AWAIT && st->b->a != NULL &&
            st->b->a->kind == VELO_AST_IDENT && st->b->a->text_len == nl &&
            st->b->a->text != NULL && memcmp(st->b->a->text, nm, nl) == 0 &&
            !minted) {
            q->paired = false;
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Flow the occurrence counts cannot see (three
 * shapes, all silent wrong answers): a mint OUTSIDE the awaiting loop is one
 * cell feeding N await executions — counts 1-and-1, but the recycle on pass 1
 * leaves every later pass reading NULL, parking the owner forever. So each
 * accounted await must be PAIRED: a spawn-bind of the same name EARLIER IN
 * THE SAME STATEMENT LIST. Order matters — a rotated body (`v = await h`
 * before `h = spawn ...`) is the same hole. An await nested deeper than its
 * mint (an if-guarded await) declines conservatively: its own list holds no
 * mint. */
static bool
future_awaits_mint_paired(const velo_ast_node_t *node, const char *nm,
                          uint32_t nl)
{
    awaits_paired_q_t q = {nm, nl, true};
    (void)velo_ast_visit(node, future_awaits_mint_paired_visit, &q);
    return q.paired;
}

/* A SIBLING CENSUS lives in codegen_gate_escape.c (future_take_census /
 * future_take_paired_with_mint, behind the region-slot single-take rule).
 * They differ on purpose — this one excludes `select` and demands one await
 * per mint; that one admits a select arm and demands exactly one read — but a
 * fix to how a mint pairs with its read belongs in both.
 *
 * True when the future binding (nm,nl) may be recycled at its await site: its
 * every occurrence in @p task's body is a spawn-bind LHS or a plain-await
 * operand, one await per mint (a straight-line double await of one mint must
 * keep the cell — the second await re-reads it), none of it under a select.
 * A synthetic inline-spawn temp (…___I___fut) is recyclable by construction:
 * it exists in no source, minted and awaited back-to-back. */
static bool
future_binding_recyclable(const velo_ast_node_t *task, const char *nm,
                          uint32_t nl)
{
    static const char role[] = VELO_MANGLE_JOINT_INTERNAL "fut";
    uint32_t rl = (uint32_t)sizeof role - 1;
    if (nl > rl && memcmp(nm + nl - rl, role, rl) == 0) {
        return true;
    }
    int mints = 0;
    int awaits = 0;
    future_slot_census(task->b, nm, nl, &mints, &awaits);
    return mints >= 1 && awaits == mints &&
           count_name_idents(task->b, nm, nl) == mints + awaits &&
           future_awaits_mint_paired(task->b, nm, nl);
}

/* Emit the recycle for an awaited, consumed future binding: unpool + release
 * the cell and NULL the binding, so the pool stops growing by one future per
 * loop iteration (the measured 361 MB / 2M-iteration shape). Only for a
 * gate-approved binding; a declined one keeps the pool-until-end-of-run path.
 * Emitted AFTER the await's value copy — the child's LAST touch is its
 * terminate-time fulfill/fail, so a completed await means the pool and (until
 * its own release lands) the child are the only holders of the cell. The
 * fault bail in the park prologue jumps past this: a faulted await leaves
 * the cell pooled for velo_lang_future_pool_free. This drops only the POOL's
 * reference: the child holds its own across its resolve (acquired at the
 * spawn's mint, released after its settle, future_pool.h),
 * so a PLACED child still inside future_resolve's trailing home_sched load
 * on another core keeps the cell alive, and the last release — whichever
 * side's — is what frees. */
static void
emit_await_future_recycle(cg_t *cg, cx_node_t *fn, const velo_ast_node_t *task,
                          const char *futnm, uint32_t futnl)
{
    if (!future_binding_recyclable(task, futnm, futnl)) {
        return;
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "velo_lang_future_recycle(&velo__t->velo__futures, "));
    cx_push(cg, fn, cx_ident(cg, futnm, futnl));
    cx_push(cg, fn, cx_text(cg, ");\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_ident(cg, futnm, futnl));
    cx_push(cg, fn, cx_text(cg, " = NULL;\n"));
}

/* Emit the await-park PROLOGUE for the future named @p futnm: bump the state,
 * plant the resume label AT the readiness check (so a wake re-checks), park on
 * the mailbox (VELO_TASK_BLOCK_RECEIVE) until the future is ready, and
 * propagate a faulted child — reported per @p origin (cg_await_origin_t).
 * The caller then reads velo_future_get from @p futnm. Shared by the plain
 * await (result into a persisted local) and the compound-assign await (result
 * into a transient temp, then a += / -=).
 *
 * @p call is the park's NODE as the cancel plan keys it: the
 * AWAIT node of an explicit await, the CALL of a sync-call root or a
 * complex-extern dispatch (whose registry arm also names it in its deadline
 * message) — or a TRYPROP over that CALL, unwrapped here.
 */
static void
emit_await_park_prologue(cg_t *cg, cx_node_t *fn, uint16_t mod,
                         const velo_ast_node_t *task, const char *futnm,
                         uint32_t futnl, const local_set_t *all, int *state,
                         bool registry_park, const velo_ast_node_t *call,
                         cg_await_origin_t origin)
{
    /* Bail if a preceding fallible op ALREADY faulted — do not park.
     * Same guard the sleep park carries: under
     * the latch model a faulted statement only sets *velo__err and the
     * statements after it are skipped, so control walked straight into this
     * park and the owner WAITED for children the VM would have cancelled.
     *
     * Emitted BEFORE the resume label, exactly as the sleep park does: a task
     * arriving here for the first time is tested, while one resuming its own
     * park jumps past it — the latch cannot have been set while parked, since
     * it is the owner's own. */
    emit_fault_bail_if_latched(cg, fn, task);
    /* The plan's number, keyed as the cancel note below: a
     * sync call's CALL park on the call `!` wraps, else the await node. */
    {
        const velo_ast_node_t *rkey = call;
        while (origin == CG_AWAIT_SYNC_CALL && !registry_park && rkey != NULL &&
               rkey->kind == VELO_AST_TRYPROP) {
            rkey = rkey->a;
        }
        cg_resume_state(cg, state, rkey, -1);
    }
    cx_push(cg, fn, cx_text(cg, "velo__"));
    cx_push(cg, fn, cx_text_n(cg, task->text, task->text_len));
    cx_push(cg, fn, cx_textf(cg, "_s%d_label:;\n", *state));
    if (origin == CG_AWAIT_SYNC_CALL && !registry_park) {
        /* The await of a sync call's implicit spawn: a CALL park, whose
         * native head is the callee's cancel-join, which
         * reads this park's future. */
        cg_cancel_note_call(cg, *state, call, cx_intern(cg, futnm, futnl));
    } else {
        /* An explicit await (keyed on its AWAIT node) or a complex-extern
         * dispatch (a parking call, keyed on its CALL). */
        cg_cancel_note(cg, *state, call, -1);
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (!velo_future_is_ready("));
    cx_push(cg, fn, cx_ident(cg, futnm, futnl));
    cx_push(cg, fn, cx_text(cg, ")) {\n"));
    cg->indent++;
    /* BOUNDED first: an await inside `with Domain(<deadline>)` gets what
     * is left of the tightest enclosing budget. On expiry the scope's children
     * are cancelled, which settles this future as failed (VELO_ERROR_DEADLINE,
     * velo_cgfuture_cancel) — so the retry lands on the
     * ready test above, the future is now resolved-as-failed, and the
     * velo_future_failed arm below raises exactly as the VM does.
     *
     * The REGISTRY park needs a DIFFERENT deadline arm (R1): cancelling the
     * scope's children does not break an extern job's future (the job is no
     * nursery child), so the shared expire-and-retry shape would fall through
     * to the unbounded park and hang exactly as the recv would (the
     * vm_domain_deadline_expired rule: the deadline expiring IS the answer).
     * And the shared arm's velo_task_receive_timeout is a MAILBOX park — a
     * tier thread's fulfil sends no message, so only the timer would ever
     * wake it. The chan-send template instead: expire + FAULT on a spent
     * budget, else a BOUNDED registry park (velo_future_await_timeout) whose
     * timer resume lands on the ready test above and faults here. The job is
     * ABANDONED, never cancelled — its own references keep the fulfil safe
     * (see velo_lang_extern_dispatch_abandon's contract for the VM twin). */
    char velo__dlmsgbuf[256];
    const char *velo__dlmsg =
        registry_park
            ? extern_deadline_msg(cg, mod, call, false, velo__dlmsgbuf,
                                  sizeof velo__dlmsgbuf)
            : NULL;
    const char *pre_ddl = NULL;
    if (registry_park && emit_domain_deadline_fail_preamble(
                             cg, fn, task, mod, velo__dlmsg, &pre_ddl)) {
        cx_push(cg, fn, lower_async_persist_locals(cg, all));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", *state));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "return velo_future_await_timeout(velo__self, "));
        cx_push(cg, fn, cx_ident(cg, futnm, futnl));
        cx_push(cg, fn,
                cx_textf(cg,
                         ", velo_cgdomain_remaining_ms(%s, "
                         "velo__dnow));\n",
                         pre_ddl));
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    } else if (!registry_park) {
        emit_domain_deadline_park(cg, fn, task, mod, all, *state);
    }
    cx_push(cg, fn, lower_async_persist_locals(cg, all));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "velo__self->user_state = %d;\n", *state));
    cx_push(cg, fn, cx_indent(cg));
    if (registry_park) {
        /* The FUTURE-REGISTRY park (S7b): a complex extern job's resolver
         * is a TIER THREAD — it sends no mailbox message, so the mailbox
         * park below would strand this task forever (measured: the task
         * was freed at its own BLOCK_RECEIVE, the engine idled out, and
         * the driver printed the zeroed result). The registry park is
         * woken by the fulfil through the engine's future poll — the S6a
         * keep-alive is the wake on a pairless host — and works at
         * either task tier, exactly as the channel park's comment
         * records. */
        cx_push(cg, fn, cx_text(cg, "return velo_future_await(velo__self, "));
        cx_push(cg, fn, cx_ident(cg, futnm, futnl));
        cx_push(cg, fn, cx_text(cg, ");\n"));
    } else {
        cx_push(cg, fn, cx_text(cg, "VELO_TASK_BLOCK_RECEIVE(velo__self);\n"));
    }
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    if (origin == CG_AWAIT_SYNC_CALL && !registry_park &&
        cg->native_has_set_stdio) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_stdio_call_return("));
        cx_push(cg, fn, cx_ident(cg, futnm, futnl));
        cx_push(cg, fn, cx_text(cg, ");\n"));
    }
    /* A faulted child fails its future; propagate that (the owner faults)
     * rather than reading the zero velo_future_get leaves — matching the VM.
     * Under `await h ! TaskFault` only a failure the view does not observe
     * (faultmsg.h velo_lang_task_fault_observable) raises; the read
     * (emit_await_fault_view_read) turns every other into the value. A view
     * program always latches fallible: its future comes from a spawn. */
    bool view = origin == CG_AWAIT_EXPLICIT && await_is_fault_view(call);
    if (view && !cg->native_has_fallible) {
        cg_fail(cg, call, VELO_CG_UNSUPPORTED,
                "an `await h ! TaskFault` in a program without the fault "
                "latch (gate drift)");
        return;
    }
    if (cg->native_has_fallible) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "if (velo_future_failed("));
        cx_push(cg, fn, cx_ident(cg, futnm, futnl));
        if (view) {
            cx_push(cg, fn,
                    cx_text(cg, ") && !velo_lang_task_fault_observable("
                                "velo_future_error("));
            cx_push(cg, fn, cx_ident(cg, futnm, futnl));
            cx_push(cg, fn, cx_text(cg, ")"));
        }
        cx_push(cg, fn, cx_text(cg, ")) {\n"));
        /* A sync call's broken future is its block's deadline cut, raised
         * with the VM relabel's code (velo_cgfuture_sync_call_code). */
        const char *code_of = origin == CG_AWAIT_SYNC_CALL && !registry_park
                                  ? "velo_cgfuture_sync_call_code("
                                  : "velo_future_error(";
        cx_push(cg, fn, cx_indent(cg));
        cx_push(
            cg, fn,
            cx_textf(cg, "    *velo__err = (velo_error_code_t)%s", code_of));
        cx_push(cg, fn, cx_ident(cg, futnm, futnl));
        cx_push(cg, fn, cx_text(cg, ");\n"));
        cx_push(cg, fn, cx_indent(cg));
        if (origin == CG_AWAIT_SYNC_CALL) {
            /* The callee's own site and message, first-wins, so the bail's
             * statement-cursor latch below becomes a no-op when a site was
             * carried (lower_return_fault_site stamps a callee's `return`
             * expression, so it carries one too); a future that carries none
             * (a cancelled child, an extern job) keeps the call site and the
             * generic wording. */
            cx_push(cg, fn, cx_text(cg, "    if (!velo_cgfault_adopt("));
            cx_push(cg, fn, cx_ident(cg, futnm, futnl));
            cx_push(cg, fn, cx_text(cg, ")) {\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "        velo_cgmsg(velo_cgawaited_text("
                                "*velo__err));\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn, cx_text(cg, "    }\n"));
        } else {
            /* EXPLICIT: latch this await's generic wording, and print the
             * child's own fault line now -- before the latched fault is
             * ever reported. */
            cx_push(cg, fn,
                    cx_textf(cg, "    velo_cgmsg(\"%s\");\n",
                             velo_lang_fault_text(
                                 VELO_LANG_FAULT_AWAITED_TASK_FAILED)));
            emit_child_fault_print(cg, fn, futnm, futnl);
        }
        cx_push(cg, fn, cx_indent(cg));
        emit_fault_bail_goto(cg, fn, task);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
}

/* Emit one `<name> = await <future>` park reading the future named @p futnm:
 * the park prologue, then read the result into `name`. The future name is
 * passed explicitly so both a source future IDENT (two-statement await) and a
 * synthetic temp (an INLINE await-spawn's future) share this one park. */
/* True if a value of ctype @p ct crosses a task boundary BY REFERENCE (so the
 * producer put it in a region the consumer must adopt): a struct / str / List /
 * Set / Dict pointer, or a sum/protocol {tag,obj} whose obj is by-ref. A
 * scalar/enum crosses by value. @p proto is set for the sum/protocol case (its
 * value is a velo_cgproto, not a void*). Shared by BOTH by-ref transports — an
 * await/select result and a channel element — so the two cannot disagree about
 * what "by reference" means. The GATE guarantees anything by-ref that reaches
 * emission is boundary-copyable (else the program boxed), so the ctype alone
 * classifies it — with ONE deliberate mismatch this classification tolerates:
 * an @extern HANDLE result (struct_is_extern_handle) is CT_STRUCT here, so
 * the consumer reads the 16-byte {value, region} pair, while its producer
 * fulfils only the raw 8-byte pointer (struct_decl_boundary_copyable bails
 * on extern structs — no region ever rides along). The narrower payload is
 * safe BY CONTRACT, not by luck: the pair local is zero-initialised and
 * velo_future_get clamps to the future's size, so the region half stays
 * NULL and adopt/track/destroy are NULL-safe. Both the sync-call-to-async
 * result (CPLX-CALLEE-HANDLES) and an explicit `await` of a handle-returning
 * spawn produce this shape; if either defense is ever removed, this is the
 * read that breaks. */
bool
boundary_value_is_byref(cg_ctype_t ct, bool *proto)
{
    /* CT_TUPLE (like CT_ERRUNION) is deliberately ABSENT: both are by-value
     * per-shape structs whose payload C TYPE cannot be a hardcoded string
     * here, so each consumer that can meet one has its own pre-branch (the
     * await park, the select capture — supplying the tup_cname_buf /
     * eu_cname_buf name), and the "false" this function answers routes the
     * rest (region-slot classification) down the by-value pool path, which
     * is correct for them. The CHANNEL sites ask
     * chan_payload_rides_envelope instead, which adds both by-value
     * records (a tuple, a `T | None`).
     *
     * CT_FUNC: a function value is a record POINTER
     * whose record the child re-mints into its region (lower_child_future_
     * fulfill's closure arm), so an await / select read takes the `void *`
     * by-ref payload and adopts the region, and a binding holding one gets a
     * region slot like a struct's. A channel element of one (a bare pure
     * function value, the E7 cell) rides the same by-ref payload; one nested
     * in an element is refused by the checker's reach walk. */
    *proto = ct_is_cgproto(ct);
    return *proto || ct == CT_STRUCT || ct == CT_STRING || ct == CT_LIST_I64 ||
           ct == CT_SET_I64 || ct == CT_SET_STR || ct == CT_SET_STRUCT ||
           ct == CT_DICT_SI || ct == CT_DICT_II || ct == CT_DICT_STRUCT ||
           ct == CT_ARRAY || ct == CT_FUNC;
}

/* Read a BY-REF await/select result: the child published {value, region}; get
 * it, ADOPT the region (SEALED -> ADOPTED) and TRACK it in the owner's pool
 * (freed at terminate), then assign the value into @p nm. @p val_type is the
 * payload's value C type as a string: "void *" for a pointer result (converts
 * implicitly to nm's pointer type), "velo_cgproto" for a sum/protocol, or the
 * per-program error-union typedef name (eu_cname_buf) for a fallible child's
 * result. velo__pl is a transient scoped to the block (read after the park,
 * consumed at once), so it needs no persistence. Shared by the await park and
 * the select capture. @p refuse_edge, non-NULL for a protocol result its
 * child's copy may have refused (VELO_CGPROTO_REFUSED_TAG, DEC-ND-6), names
 * the edge the fault reports; the region is then tracked, nothing is bound and
 * @p task bails at the await's own site. */
static void
emit_await_region_read_ex(cg_t *cg, cx_node_t *fn, const char *futnm,
                          uint32_t futnl, const char *dest,
                          const velo_ast_node_t *bind, const char *nm,
                          uint32_t nl, const char *val_type,
                          cg_ctype_t adopt_handle, bool adopt_handles,
                          const char *refuse_edge, const velo_ast_node_t *task)
{
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "{\n"));
    cg->indent++;
    /* Zero-init: if the child faulted its future (e.g. OOM in
     * region_fulfill_open) and this program carries no fallible-op failure
     * guard (native_has_fallible is false), velo_future_get leaves velo__pl
     * indeterminate. A {0} makes velo__rgn NULL (adopt/track/destroy are all
     * NULL-safe) and the value NULL, degrading cleanly instead of adopting a
     * garbage pointer. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_textf(cg,
                     "struct { %s velo__v; velo_region_t *velo__rgn; } "
                     "velo__pl = {0};\n",
                     val_type));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo_future_get("));
    cx_push(cg, fn, cx_ident(cg, futnm, futnl));
    cx_push(cg, fn, cx_text(cg, ", &velo__pl, sizeof velo__pl);\n"));
    if (adopt_handle == CT_SOCKET || adopt_handle == CT_FILE) {
        /* A `Socket ! E` union's ok half: the child MOVED the
         * handle into a holder the cell owns (velo_lang_socket_fulfill_
         * moved); take it into this task's own pool now, before anything
         * can release the cell and close it. A no-op on the error half (no
         * holder), on a re-read (the first taker cleared it) and on a
         * borrowed handle. The region below is NULL on the ok half. */
        cx_push(cg, fn, cx_indent(cg));
        bool sock = adopt_handle == CT_SOCKET;
        cx_push(cg, fn,
                cx_textf(cg, "velo_lang_%s_adopt_moved(",
                         sock ? "socket" : "file"));
        cx_push(cg, fn, cx_ident(cg, futnm, futnl));
        cx_push(cg, fn,
                cx_textf(cg, ", %s, &velo__pl, sizeof velo__pl);\n",
                         sock ? "velo__sockets" : "velo__files"));
    }
    if (adopt_handles) {
        /* The struct's handles: into this task's pools before anything can
         * release the cell and close them. The region is taken below. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_lang_handle_holder_adopt("));
        cx_push(cg, fn, cx_ident(cg, futnm, futnl));
        cx_push(cg, fn,
                cx_textf(cg, ", %s, &velo__pl, sizeof velo__pl);\n",
                         cg_handle_pool_args(cg)));
    }
    /* TAKE the region FROM THE CELL, never from the payload.
     * The payload is the cell's immutable answer to EVERY read, so its region
     * field names the region on a second await of the same future too —
     * adopting that field asserted on an already-ADOPTED region (rc 134
     * natively, where the VM answers the same value twice), and past the
     * assert tracked one region twice (a double destroy at terminate). The
     * cell's record names it only until the first taker clears it, so a
     * re-read gets NULL — adopt/track/the slot store are NULL-safe — and its
     * value points into the region the first taker owns: one value for both
     * awaits, the VM's cache-in-the-cell model (vm.c result_holder_adopt).
     * The per-binding SLOT below must never be that first taker for a
     * re-awaitable future — its next re-adopt would destroy a region the
     * re-read still points into — which is collect_slot_candidate's
     * single-take rule (future_taken_once, codegen_gate_escape.c), not this
     * site's. */
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_text(cg, "velo_region_t *velo__rgn = velo_future_take_region("));
    cx_push(cg, fn, cx_ident(cg, futnm, futnl));
    cx_push(cg, fn, cx_text(cg, ");\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo_region_adopt(velo__rgn);\n"));
    /* The take is ALSO the forget: the consumer now owns this region, so the
     * transport must stop recording it.
     *
     * Not belt-and-braces — without it the reclaim in
     * velo_lang_future_pool_free is a USE-AFTER-FREE rather than a no-op. The
     * slot branch below DESTROYS the previous crossing's region on each
     * re-adopt, while a select's futures are never recyclable
     * (future_binding_recyclable excludes anything under a select), so
     * iteration 1's future sits in the pool still naming a region iteration 2
     * has freed. Measured: ASan heap-use-after-free in
     * velo_region_destroy_if_unadopted at the block's drain-join. The state
     * check alone is not a discriminator once an adopter frees; ownership
     * leaving the future is what the reclaim actually keys on, and this is
     * where that happens.
     *
     * ONE site covers every by-ref kind, the mirror of the producer's single
     * region_fulfill_close. */
    /* A UNION or TUPLE capture does not by itself earn a slot --
     * boundary_value_is_byref excludes CT_ERRUNION, so
     * collect_region_slot_walk classifies it to the pool path: a select/await
     * loop over unions retains one region per iteration until terminate
     * (slice-1 behaviour). A union / tuple MEMBER of a retyped name whose
     * by-ref member did earn the name a slot adopts through that slot too
     * (the test is by name) -- sound, because any read of such
     * a member (a match, a `!`, an index) escapes the name, so it takes the
     * slot only while unread. */
    /* A HOISTED destination (@p dest) is never a per-binding slot: the slot
     * set is keyed on velo local names (collect_region_slot_walk), and the
     * match temp is not one — so it takes the POOL path below, where the
     * region is tracked and freed at terminate. Correct and not a fallback:
     * the temp dies with the match, so there is no long-lived re-adopt for a
     * slot to bound. */
    if (refuse_edge != NULL) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "if (velo__pl.velo__v.velo__tag == "
                            "VELO_CGPROTO_REFUSED_TAG) {\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "    velo_lang_region_track(velo__regions, "
                            "velo__rgn);\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg,
                         "    velo_cgcross_fault_note(\"%s\", (const char *)"
                         "velo__pl.velo__v.velo__obj, velo__err);\n",
                         refuse_edge));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "    "));
        emit_fault_bail_goto(cg, fn, task);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "} else {\n"));
        cg->indent++;
    }
    if (dest == NULL && cg->region_slots != NULL &&
        local_seen(cg->region_slots, nm, nl)) {
        /* Per-binding slot (escape-gated): the previous crossing's region is
         * dead the moment this binding re-adopts — destroy it and park the
         * new one, so a long-lived await loop holds ONE region, not one per
         * iteration. First adopt destroys the calloc'd NULL (safe). ASSUMES
         * each adopt delivers a FRESH region, i.e. every future this binding
         * reads is taken ONCE: a re-read takes NULL and points into the
         * region the first read took, so a slot holding (or later destroying)
         * that region would free it under a live alias. The slot set enforces
         * it — collect_region_slot_walk admits a binding only when every
         * future it reads passes future_taken_once. */
        /* `dest == NULL` already proved this reachable only from the
         * BINDING form (hoisted callers always pass a non-NULL
         * dest with `nm = NULL`, so this branch's short-circuit is what
         * keeps the two mutually exclusive) — restated for the analyzer,
         * which does not carry that cross-parameter fact through
         * binding_region_name's own call graph (its `bind` parameter has a
         * caller elsewhere that passes NULL on purpose). */
        assert(nm != NULL);
        char rn[CG_FOR_TEMP_NAME_MAX];
        int m = binding_region_name(nm, nl, rn, sizeof rn);
        const char *rdup = cx_intern(cg, rn, (uint32_t)m);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_region_destroy(velo__t->"));
        cx_push(cg, fn, cx_ident(cg, rdup, (uint32_t)m));
        cx_push(cg, fn, cx_text(cg, ");\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo__t->"));
        cx_push(cg, fn, cx_ident(cg, rdup, (uint32_t)m));
        cx_push(cg, fn, cx_text(cg, " = velo__rgn;\n"));
    } else {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_text(cg, "velo_lang_region_track(velo__regions, "
                            "velo__rgn);\n"));
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, park_dest(cg, dest, bind, nm, nl));
    cx_push(cg, fn, cx_text(cg, " = velo__pl.velo__v;\n"));
    if (refuse_edge != NULL) {
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
}

/* emit_await_region_read_ex for every by-ref read that carries no moved
 * handle — all but a `Socket ! E` await. */
void
emit_await_region_read(cg_t *cg, cx_node_t *fn, const char *futnm,
                       uint32_t futnl, const char *dest,
                       const velo_ast_node_t *bind, const char *nm, uint32_t nl,
                       const char *val_type)
{
    emit_await_region_read_ex(cg, fn, futnm, futnl, dest, bind, nm, nl,
                              val_type, /*adopt_handle=*/CT_OTHER,
                              /*adopt_handles=*/false, /*refuse_edge=*/NULL,
                              /*task=*/NULL);
}

/* @ref emit_await_region_read_refusable (codegen_async_internal.h). */
void
emit_await_region_read_refusable(cg_t *cg, cx_node_t *fn, const char *futnm,
                                 uint32_t futnl, const char *dest,
                                 const velo_ast_node_t *bind, const char *nm,
                                 uint32_t nl, const char *edge,
                                 const velo_ast_node_t *task)
{
    emit_await_region_read_ex(cg, fn, futnm, futnl, dest, bind, nm, nl,
                              "velo_cgproto", /*adopt_handle=*/CT_OTHER,
                              /*adopt_handles=*/false, edge, task);
}

/* A CT_BOOL await destination reads through a zeroed int64 and tests != 0.
 * The future's payload may be 1 byte (a velo task's C bool fulfil) or 8
 * bytes (an extern-complex block's normalized int64); velo_future_get
 * copies min(stored, cap), so this ONE read shape is correct for both
 * producers on either endianness — while a bare `sizeof <bool-var>` read
 * copied one byte of an int64 payload and dropped the value
 * (probe-measured: a dispatched isalpha(65) came back False). This is
 * the ONE normalization point for a dispatched bool (the trampoline
 * stores raw), so it is load-bearing and its pin can fail. Wired at
 * the named await and the select capture; the await-EXPRESSION
 * transients (velo__xaw/velo__xawr) keep the sizeof read — see the
 * invariant comment there. */
void
emit_await_get_bool(cg_t *cg, cx_node_t *fn, const char *futnm, uint32_t futnl,
                    const char *dest, const velo_ast_node_t *bind,
                    const char *nm, uint32_t nl)
{
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "int64_t velo__bi = 0;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo_future_get("));
    cx_push(cg, fn, cx_ident(cg, futnm, futnl));
    cx_push(cg, fn, cx_text(cg, ", &velo__bi, sizeof velo__bi);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, park_dest(cg, dest, bind, nm, nl));
    cx_push(cg, fn, cx_text(cg, " = velo__bi != 0;\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
}

/* Read a Slice B COMPLEX-extern native (transparent) struct RESULT
 * (scheduler-scale). Unlike every other complex-extern return (the raw
 * scalar/handle bytes emit_async_await_park_named's plain read handles),
 * a struct result's future carries the REAL C header struct BY VALUE
 * (emit_extern_cpx_wrappers' velo__ret.velo__s, fulfilled at its own
 * sizeof) — never the pointer-to-arena-struct representation every other
 * native CT_STRUCT value uses, and never the {value, region} pair a
 * velo-callee's by-ref result rides (there is no region here: nothing
 * about this crossing is a spawn). So this unpacks field-by-field
 * through the struct's own arena constructor (`velo_new_<Name>`, the
 * same one an ordinary `Name(...)` construction calls) — the mirror of
 * Slice A's arg-pack loop and of the SYNC wrapper's own struct-RESULT
 * unpack (emit_extern_wrappers) — so the awaited value is a fresh,
 * arena-owned velo struct exactly like the VM's extern_unmarshal mints
 * one for the same call. Field ORDER is the declared order (DEC-CX-4's
 * modelled-offset contract): the constructor takes every field
 * positionally, and C's implicit numeric conversion widens each
 * extern-width member (e.g. int32_t) to the constructor's velo-native
 * parameter type (int64_t/double) with no explicit cast needed here. */
static void
emit_await_complex_struct_result(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                 const velo_ast_node_t *sdecl,
                                 const char *futnm, uint32_t futnl,
                                 const velo_ast_node_t *bind, const char *nm,
                                 uint32_t nl)
{
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, lower_native_struct_c_type(cg, mod, sdecl));
    cx_push(cg, fn, cx_text(cg, " velo__cpxret = {0};\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo_future_get("));
    cx_push(cg, fn, cx_ident(cg, futnm, futnl));
    cx_push(cg, fn, cx_text(cg, ", &velo__cpxret, sizeof velo__cpxret);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, park_dest(cg, NULL, bind, nm, nl));
    cx_push(cg, fn, cx_text(cg, " = "));
    cx_push(
        cg, fn,
        cx_delegate2(cg, cx_emit_ctor_cname, mod, sdecl, NULL, NULL, 0, NULL));
    cx_push(cg, fn, cx_text(cg, "(velo__arena"));
    for (size_t f = 0; f < sdecl->items.count; f++) {
        const velo_ast_node_t *fld = sdecl->items.items[f];
        cx_push(cg, fn, cx_text(cg, ", velo__cpxret."));
        cx_push(cg, fn, cx_text_n(cg, fld->text, fld->text_len));
    }
    cx_push(cg, fn, cx_text(cg, ");\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
}

/* Emit the runtime="complex" DISPATCH half of the sync-call-to-async
 * shape (S7b): `<ftmp> = velo_extcpx_<name>(velo__err,
 * &velo__t->velo__futures, args...);` — the wrapper mints the future,
 * packs the ret-first arg block, and posts the job; on failure it sets
 * *velo__err and returns NULL, which the await park's PRE-FAULT guard
 * turns into a clean bail (no explicit check needed here — the same
 * guard every park carries). The velo-callee twin is
 * lower_native_async_spawn_call; the park half is shared unchanged. */
void
emit_async_complex_dispatch(cg_t *cg, cx_node_t *fn, uint16_t mod,
                            const velo_ast_node_t *call, const char *futnm,
                            uint32_t futnl)
{
    const velo_ast_node_t *decl = callee_task_decl(cg, mod, call);
    if (decl == NULL) {
        cg_fail(cg, call, VELO_CG_UNSUPPORTED,
                "complex dispatch: unresolved callee (gate drift)");
        return;
    }
    velo_bind_result_t res;
    char errbuf[128];
    const velo_ast_node_t *at;
    if (velo_ast_bind_call(call, decl, 0, VELO_AST_BIND_MAX, &res, errbuf,
                           sizeof errbuf, &at) != 0) {
        char msg[192];
        snprintf(msg, sizeof msg, "complex dispatch: %s (gate drift)", errbuf);
        cg_fail(cg, call, VELO_CG_UNSUPPORTED, msg);
        return;
    }
    /* LEFT TO RIGHT: the arguments are C call
     * arguments of velo_extcpx_, whose order C leaves unspecified, so when
     * two or more of them could observe each other (one contains a call, or
     * keywords written out of parameter order could show it) each
     * non-constant argument is first evaluated into a temp, one C STATEMENT
     * each, in evaluation order (velo_ast_bind_eval_order) -- the spawn
     * twin's posture
     * (lower_native_async_spawn_call: straight-line statements plus its own
     * declaration window, which also declares any temp a nested call in an
     * argument reserves). The temps are typed from the ARGUMENT, never the
     * boundary annotation (an `f64` parameter's ctype is CT_INT). */
    bool any_effect = false;
    for (int i = 0; i < res.nfixed; i++) {
        any_effect = any_effect || node_has_call(res.fixed[i]);
    }
    int order[VELO_AST_BIND_UNITS];
    bool reorder = false;
    int norder = velo_ast_bind_eval_order(&res, order, &reorder);
    bool hoist = (res.nfixed >= 2 && any_effect) || reorder;
    int arg_temp_start = cg->n_arg_temps;
    int arg_seq_saved = cg->arg_seq_active;
    cg->arg_seq_active = 1;
    cg->arg_seq_depth++; /* an inner window: see cg_fn_seq_drain */
    cg->indent++;
    cx_node_t *argseq = cx_seq(cg);
    cx_node_t *vals[VELO_AST_BIND_MAX] = {0};
    for (int k = 0; k < (reorder ? norder : res.nfixed); k++) {
        int i = reorder ? order[k] : k;
        if (i < 0 || i >= res.nfixed) {
            continue; /* only the fixed parameters are arguments here */
        }
        /* Reader 5. Unlike spawn and the two call_to_async_ok forms, this
         * statement shape (stmt_is_complex_none_call) carries NO arity fence,
         * so the binder really can hand it a callee DEFAULT — which then has
         * to lower in the callee's module like every other one. */
        const velo_ast_node_t *cprm =
            (size_t)i < decl->items.count ? decl->items.items[i] : NULL;
        const velo_ast_node_t *arg = res.fixed[i];
        cx_node_t *v =
            lower_native_expr(cg, bound_arg_mod(cprm, arg, decl, mod), arg);
        if (!hoist || cg_arg_is_const_literal(arg)) {
            vals[i] = v;
            continue;
        }
        const char *tn =
            cg_arg_temp_new(cg, ctype_of(arg), expr_struct(arg), arg->rtype);
        if (tn == NULL) {
            vals[i] = v;
            continue;
        }
        cx_push(cg, argseq, cx_indent(cg));
        cx_push(cg, argseq, cx_text(cg, tn));
        cx_push(cg, argseq, cx_text(cg, " = ("));
        cx_push(cg, argseq, v);
        cx_push(cg, argseq, cx_text(cg, ");\n"));
        vals[i] = cx_text(cg, tn);
    }
    cg->arg_seq_active = arg_seq_saved;
    cg->arg_seq_depth--;
    bool block = cg->n_arg_temps > arg_temp_start;
    cg->indent--;
    if (block) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "{\n"));
        cg->indent++;
        cg_arg_temp_flush(cg, mod, fn, arg_temp_start);
        cx_push(cg, fn, argseq);
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_ident(cg, futnm, futnl));
    cx_push(cg, fn, cx_text(cg, " = "));
    cx_push(cg, fn,
            cx_delegate2(cg, cx_emit_user_name_pfx, mod, decl, "velo_extcpx_",
                         NULL, 0, NULL));
    cx_push(cg, fn, cx_text(cg, "(velo__err, &velo__t->velo__futures"));
    for (int i = 0; i < res.nfixed; i++) {
        if (vals[i] == NULL) {
            cg_fail(cg, call, VELO_CG_UNSUPPORTED,
                    "complex dispatch: an Out[T] parameter bound to no "
                    "argument (gate drift)");
            return;
        }
        cx_push(cg, fn, cx_text(cg, ", "));
        cx_push(cg, fn, vals[i]);
    }
    cx_push(cg, fn, cx_text(cg, ");\n"));
    if (block) {
        cg->indent--;
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "}\n"));
    }
}

/* Park on a future and DISCARD its value (GIR1: the bare `-> None`
 * complex-call statement — there is no destination to read into). The
 * prologue's failed-check and the recycle are the named park's,
 * unchanged; only the value read is absent. Every caller is a PLAIN-CALL
 * statement (a GIR1 dispatch), so
 * the origin is CG_AWAIT_SYNC_CALL by construction.
 *
 * NOT PINNABLE: flipping this origin to EXPLICIT changes no observable report.
 * A GIR1 dispatch's producer is a tier thread that carries no fault detail,
 * so velo_cgfault_adopt declines either way. (emit_async_discard_call has no
 * CT_VOID arm: ctype_of never answers CT_VOID for a call, so a `-> None`
 * callee's discarded call takes the typed-temp park,
 * sync_call_async_fault_discarded_none.) */
void
emit_async_await_park_discard(cg_t *cg, cx_node_t *fn, uint16_t mod,
                              const velo_ast_node_t *task, const char *futnm,
                              uint32_t futnl, const local_set_t *all,
                              int *state, const velo_ast_node_t *call)
{
    emit_await_park_prologue(cg, fn, mod, task, futnm, futnl, all, state,
                             /*registry_park=*/true, call, CG_AWAIT_SYNC_CALL);
    emit_await_future_recycle(cg, fn, task, futnm, futnl);
}

static void emit_await_value_read(cg_t *cg, cx_node_t *fn, uint16_t mod,
                                  const velo_ast_node_t *task, const char *dest,
                                  const velo_ast_node_t *bind, const char *nm,
                                  uint32_t nl, cg_ctype_t ct,
                                  const velo_ast_node_t *sdecl,
                                  const struct velo_lang_type *ltype,
                                  const char *futnm, uint32_t futnl,
                                  bool registry_park);

/* @ref emit_await_fault_view_read (codegen_async_internal.h). The read half of
 * `r = await h ! TaskFault` (@p aw: the AWAIT, or a select CASE whose TYPE
 * node `c` names the view; @p vt is the widened union r holds), after a park
 * or poll that already raised a failure the view does not observe. A FAILED
 * future becomes the prelude's TaskFault in the error half, built as the VM's
 * vm_task_fault_value builds it, from the detail the child carried (cgrt.h
 * velo_cgfault_task_read; its twin is vm_child_fault_read). A settled one is
 * read exactly as a plain await of the child reads it, into a transient, then
 * becomes the ok half; a fallible child's own union copies across whole, since
 * an error half's tag is its struct's program-wide index (struct_index), which
 * the widened set keeps. */
void
emit_await_fault_view_read(cg_t *cg, cx_node_t *fn, uint16_t mod,
                           const velo_ast_node_t *task,
                           const velo_ast_node_t *aw, const char *dest,
                           const velo_ast_node_t *bind, const char *nm,
                           uint32_t nl, const struct velo_lang_type *vt,
                           const char *futnm, uint32_t futnl)
{
    char eun[CG_CNAME_BUF_MAX];
    const struct velo_lang_type *child = fault_view_child_type(aw);
    const velo_ast_node_t *tf =
        aw->kind == VELO_AST_CASE ? aw->c->named_decl : aw->named_decl;
    if (child == NULL || tf == NULL ||
        !eu_cname_buf_sync_moved(cg, vt, eun, sizeof eun)) {
        cg_fail(cg, aw, VELO_CG_UNSUPPORTED,
                "an `await h ! TaskFault` union could not be named natively "
                "(gate drift)");
        return;
    }
    cg_ctype_t cct = ctype_of_type(child);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "if (velo_future_failed("));
    cx_push(cg, fn, cx_ident(cg, futnm, futnl));
    cx_push(cg, fn, cx_text(cg, ")) {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo_lang_task_fault_t velo__tf;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo_cgfault_task_read("));
    cx_push(cg, fn, cx_ident(cg, futnm, futnl));
    cx_push(cg, fn, cx_text(cg, ", velo_cg_fault_site, &velo__tf);\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "%s velo__fv = {0};\n", eun));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo__fv.velo__is_err = 1;\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_textf(cg, "velo__fv.velo__err = (velo_cgproto){%d, ",
                     struct_index(cg, tf)));
    cx_push(cg, fn,
            cx_delegate2(cg, cx_emit_ctor_cname, tf->mod_id, tf, NULL, NULL, 0,
                         NULL));
    cx_push(cg, fn,
            cx_text(cg, "(velo__arena, velo_cgstr_lit(velo__arena, "
                        "velo__tf.task, (int64_t)velo__tf.task_len), "
                        "velo_cgstr_copy_bytes(velo__arena, velo__tf.text, "
                        "(int64_t)strlen(velo__tf.text)), velo__tf.code, "
                        "velo__tf.line, velo__tf.spawn_line)};\n"));
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, park_dest(cg, dest, bind, nm, nl));
    cx_push(cg, fn, cx_text(cg, " = velo__fv;\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "} else {\n"));
    cg->indent++;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "%s velo__fv = {0};\n", eun));
    if (!fault_view_ok_is_unit(aw, vt)) {
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_delegate2(cg, cx_emit_native_type, mod, nominal_decl(child),
                             NULL, child, (int)cct, NULL));
        cx_push(cg, fn, cx_text(cg, "velo__fvc;\n"));
        emit_await_value_read(cg, fn, mod, task, "velo__fvc", /*bind=*/NULL,
                              /*nm=*/NULL, /*nl=*/0, cct, nominal_decl(child),
                              child, futnm, futnl, /*registry_park=*/false);
        cx_push(cg, fn, cx_indent(cg));
        if (cct == CT_ERRUNION) {
            cx_push(cg, fn,
                    cx_text(cg, "velo__fv.velo__is_err = "
                                "velo__fvc.velo__is_err;\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "velo__fv.velo__ok = velo__fvc.velo__ok;\n"));
            cx_push(cg, fn, cx_indent(cg));
            cx_push(cg, fn,
                    cx_text(cg, "velo__fv.velo__err = velo__fvc.velo__err;\n"));
        } else {
            cx_push(cg, fn, cx_text(cg, "velo__fv.velo__ok = velo__fvc;\n"));
        }
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, park_dest(cg, dest, bind, nm, nl));
    cx_push(cg, fn, cx_text(cg, " = velo__fv;\n"));
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
}

/* Emit the await half of a sync-call-to-async root into @p dest / @p nm
 * .
 *
 * ONE BODY. The binding form `x = f(...)` comes through
 * emit_async_await_park_named below, which looks the destination's type up by
 * the velo local's NAME; a `match f(...):` SUBJECT, a discarded `f(...)`
 * statement (emit_async_discard_call) and a converting binding's temp
 * (emit_async_call_park_temp) come straight here instead, with
 * @p dest naming their own anonymous temp and @p dct / @p dsdecl / @p dltype
 * supplied by the caller — there IS no velo local of that name for
 * native_local_type to find. Routing all non-void hoists through this body
 * rather than giving each a copy is the whole point: the park prologue, the
 * five destination shapes (complex-struct / error-union / tuple / by-ref /
 * scalar), the bool width normalisation and the future recycle are written
 * ONCE, so the three spellings of the same program cannot lower differently.
 *
 * @p dest is a RAW C name (never mangled); when it is non-NULL, @p nm / @p nl
 * are unused, and @p registry_park may be set only for a scalar or handle
 * result (emit_async_call_park_temp): the native-struct RESULT read
 * (emit_await_complex_struct_result) is the one payload shape below that
 * still writes through a velo LOCAL's name, so hoisted_async_call_ok refuses
 * a runtime="complex" `@extern` subject/statement and
 * async_call_bind_type_ok a converting binding of its struct result. A GIR1
 * bare `-> None` complex-call statement never reaches this function (its future
 * carries no payload): it uses emit_async_await_park_discard, which reads
 * nothing. A discarded velo `-> None` call DOES come here, into a typed temp.
 */
void
emit_async_await_park_into(
    cg_t *cg, cx_node_t *fn, uint16_t mod, const velo_ast_node_t *task,
    const char *dest, const velo_ast_node_t *bind, const char *nm, uint32_t nl,
    cg_ctype_t dct, const velo_ast_node_t *dsdecl,
    const struct velo_lang_type *dltype, const char *futnm, uint32_t futnl,
    const local_set_t *all, int *state, bool registry_park,
    const velo_ast_node_t *call, cg_await_origin_t origin)
{
    emit_await_park_prologue(cg, fn, mod, task, futnm, futnl, all, state,
                             registry_park, call, origin);
    const velo_ast_node_t *sdecl = dsdecl;
    const struct velo_lang_type *ltype = dltype;
    cg_ctype_t ct = dest != NULL ? dct
                                 : cg_frame_bind_type(cg, mod, task, bind, nm,
                                                      nl, &sdecl, &ltype);
    if (origin == CG_AWAIT_EXPLICIT && await_is_fault_view(call)) {
        emit_await_fault_view_read(cg, fn, mod, task, call, dest, bind, nm, nl,
                                   ltype, futnm, futnl);
    } else {
        emit_await_value_read(cg, fn, mod, task, dest, bind, nm, nl, ct, sdecl,
                              ltype, futnm, futnl, registry_park);
    }
    emit_await_future_recycle(cg, fn, task, futnm, futnl);
}

/* Read the awaited future @p futnm's value, of ctype @p ct (@p sdecl,
 * @p ltype), into @p dest / the binding @p nm: the five payload shapes
 * (complex-struct / error-union / tuple / by-ref / scalar) and the bool width
 * normalisation. The park and the recycle are the caller's. */
static void
emit_await_value_read(cg_t *cg, cx_node_t *fn, uint16_t mod,
                      const velo_ast_node_t *task, const char *dest,
                      const velo_ast_node_t *bind, const char *nm, uint32_t nl,
                      cg_ctype_t ct, const velo_ast_node_t *sdecl,
                      const struct velo_lang_type *ltype, const char *futnm,
                      uint32_t futnl, bool registry_park)
{
    if (!registry_park && cg_result_keeps_sessions(cg, ltype)) {
        /* The child's TLS sessions, before anything can release the cell and
         * free one this result holds. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_lang_handle_holder_take("));
        cx_push(cg, fn, cx_ident(cg, futnm, futnl));
        cx_push(cg, fn, cx_textf(cg, ", %s);\n", cg_handle_pool_args(cg)));
    }
    /* A COMPLEX-extern future's payload is one of two shapes, NEVER the
     * {value, region} pair a velo child's by-ref result rides: the RAW
     * 8-BYTE scalar/handle result (the job fulfils the block's ret union's
     * first bytes), or — scheduler-scale Slice B — a native (transparent)
     * struct RESULT fulfilled BY VALUE at its own sizeof. Without the
     * guard below a HANDLE-returning complex extern routed to
     * emit_await_region_read and read a 16-byte payload from an 8-byte
     * fulfil (review: it "worked" only because velo_future_get caps at
     * the payload size and the zeroed region pointer made adopt a no-op —
     * the two-protocols-on-one-value shape). A native struct result needs
     * its OWN read (emit_await_complex_struct_result): unlike every other
     * CT_STRUCT value in native codegen, this one is NOT the usual
     * pointer-to-arena-struct representation — the future carries the
     * real C header struct's bytes, which must be unpacked field-by-field
     * through the struct's own arena constructor to produce the SAME
     * fresh velo struct the VM's extern_unmarshal mints (mirroring the
     * SYNC wrapper's own struct-RESULT unpack, emit_extern_wrappers). */
    if (registry_park && ct == CT_STRUCT && sdecl != NULL &&
        !struct_is_extern_handle(sdecl)) {
        emit_await_complex_struct_result(cg, fn, mod, sdecl, futnm, futnl, bind,
                                         nm, nl);
        return;
    }
    if (registry_park) {
        ct = ct_is_scalar(ct) || ct == CT_ENUM ? ct : CT_INT;
        sdecl = NULL;
        ltype = NULL;
    }
    if (ct == CT_ERRUNION) {
        /* A fallible child's result: the union crosses by reference (its
         * error half's obj — and a str ok half — live in the child-minted
         * region the owner adopts). The payload's value type is the
         * per-program eu typedef; the gate (domain_await_ok) admitted only
         * the ok halves eu_cname_buf renders, so failure here is a drifted
         * gate — fail loudly. */
        char eun[CG_CNAME_BUF_MAX];
        if (!eu_cname_buf_sync_moved(cg, ltype, eun, sizeof eun)) {
            cg_fail(cg, task, VELO_CG_UNSUPPORTED,
                    "an awaited error union could not be named natively");
            return;
        }
        /* cx_intern NUL-terminates now, so this +1 is redundant rather than
         * load-bearing. Kept, and the history kept with it: the val_type
         * is consumed by %s, and a bare-length
         * intern once bled the next interned string into the type name). */
        emit_await_region_read_ex(
            cg, fn, futnm, futnl, dest, bind, nm, nl,
            cx_intern(cg, eun, (uint32_t)strlen(eun) + 1),
            /*adopt_handle=*/eu_ok_ctype(ltype),
            /*adopt_handles=*/eu_ok_ctype(ltype) == CT_STRUCT &&
                struct_type_moves_handles(cg, eu_ok_type(ltype)),
            /*refuse_edge=*/NULL, /*task=*/NULL);
        return;
    }
    if (ct == CT_TUPLE) {
        /* A heterogeneous-tuple result: {value, region} exactly like the
         * union above, with the per-shape typedef as the payload type. */
        char tun[CG_CNAME_BUF_MAX];
        if (!tup_cname_buf(cg, ltype, tun, sizeof tun)) {
            cg_fail(cg, task, VELO_CG_UNSUPPORTED,
                    "an awaited tuple could not be named natively");
            return;
        }
        emit_await_region_read(cg, fn, futnm, futnl, dest, bind, nm, nl,
                               cx_intern(cg, tun, (uint32_t)strlen(tun) + 1));
        return;
    }
    bool proto = false;
    if (boundary_value_is_byref(ct, &proto)) {
        /* A protocol result a child's copy may have refused: the await
         * faults with its note (lower_child_future_fulfill). */
        const bool refusable =
            proto && ct == CT_PROTOCOL && program_has_refusal_capable(cg);
        emit_await_region_read_ex(cg, fn, futnm, futnl, dest, bind, nm, nl,
                                  proto ? "velo_cgproto" : "void *",
                                  /*adopt_handle=*/CT_OTHER,
                                  /*adopt_handles=*/ct == CT_STRUCT &&
                                      struct_type_moves_handles(cg, ltype),
                                  refusable ? "await result" : NULL, task);
        return;
    }
    if (ct == CT_SOCKET || ct == CT_FILE) {
        bool sock = ct == CT_SOCKET;
        /* A `-> Socket` / `-> File` result: the pointer by value, then the
         * MOVED handle adopted out of the cell's holder into this task's
         * own pool (velo_lang_socket_adopt_moved) — before the recycle can
         * release the cell and close it. */
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "velo_future_get("));
        cx_push(cg, fn, cx_ident(cg, futnm, futnl));
        cx_push(cg, fn, cx_text(cg, ", &"));
        cx_push(cg, fn, park_dest(cg, dest, bind, nm, nl));
        cx_push(cg, fn, cx_text(cg, ", sizeof "));
        cx_push(cg, fn, park_dest(cg, dest, bind, nm, nl));
        cx_push(cg, fn, cx_text(cg, ");\n"));
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn,
                cx_textf(cg, "velo_lang_%s_adopt_moved(",
                         sock ? "socket" : "file"));
        cx_push(cg, fn, cx_ident(cg, futnm, futnl));
        cx_push(
            cg, fn,
            cx_textf(cg, ", %s, &", sock ? "velo__sockets" : "velo__files"));
        cx_push(cg, fn, park_dest(cg, dest, bind, nm, nl));
        cx_push(cg, fn, cx_text(cg, ", sizeof "));
        cx_push(cg, fn, park_dest(cg, dest, bind, nm, nl));
        cx_push(cg, fn, cx_text(cg, ");\n"));
        return;
    }
    /* Scalar/enum result: copied by value straight into the persisted local.
     * A bool destination takes the width-agnostic read (see
     * emit_await_get_bool). */
    if (ct == CT_BOOL) {
        emit_await_get_bool(cg, fn, futnm, futnl, dest, bind, nm, nl);
        return;
    }
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "velo_future_get("));
    cx_push(cg, fn, cx_ident(cg, futnm, futnl));
    cx_push(cg, fn, cx_text(cg, ", &"));
    cx_push(cg, fn, park_dest(cg, dest, bind, nm, nl));
    cx_push(cg, fn, cx_text(cg, ", sizeof "));
    cx_push(cg, fn, park_dest(cg, dest, bind, nm, nl));
    cx_push(cg, fn, cx_text(cg, ");\n"));
}

/* The BINDING form of the await park: the destination is the velo local @p nm,
 * whose type native_local_type looks up. @ref emit_async_await_park_into. */
void
emit_async_await_park_named(cg_t *cg, cx_node_t *fn, uint16_t mod,
                            const velo_ast_node_t *task,
                            const velo_ast_node_t *bind, const char *nm,
                            uint32_t nl, const char *futnm, uint32_t futnl,
                            const local_set_t *all, int *state,
                            bool registry_park, const velo_ast_node_t *call,
                            cg_await_origin_t origin)
{
    emit_async_await_park_into(
        cg, fn, mod, task, /*dest=*/NULL, bind, nm, nl, CT_OTHER,
        /*dsdecl=*/NULL,
        /*dltype=*/NULL, futnm, futnl, all, state, registry_park, call, origin);
}

/* @ref emit_async_call_temp (codegen_async_internal.h). */
const char *
emit_async_call_temp(cg_t *cg, cx_node_t *fn, uint16_t mod,
                     const velo_ast_node_t *call)
{
    unsigned hid = cg->discard_seq++;
    char hbuf[32];
    int hn = snprintf(hbuf, sizeof hbuf, "velo__hcall%u", hid);
    uint32_t hlen = (hn > 0 && (size_t)hn < sizeof hbuf) ? (uint32_t)hn : 0;
    const char *hdest = cx_intern(cg, hbuf, hlen);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_delegate2(cg, cx_emit_native_type, mod,
                         nominal_decl(call->rtype), NULL, call->rtype,
                         (int)ctype_of(call), NULL));
    cx_push(cg, fn, cx_textf(cg, "%s;\n", hdest));
    return hdest;
}

/* @ref emit_async_call_temp_park (codegen_async_internal.h). */
void
emit_async_call_temp_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                          const velo_ast_node_t *task,
                          const velo_ast_node_t *call, const char *hdest,
                          const char *futnm, uint32_t futnl,
                          const local_set_t *all, int *state,
                          bool registry_park)
{
    emit_async_await_park_into(
        cg, fn, mod, task, hdest, /*bind=*/NULL, /*nm=*/NULL, /*nl=*/0,
        ctype_of(call), nominal_decl(call->rtype), call->rtype, futnm, futnl,
        all, state, registry_park, call, CG_AWAIT_SYNC_CALL);
}

/* @ref emit_async_call_temp_bind (codegen_async_internal.h). */
void
emit_async_call_temp_bind(cg_t *cg, cx_node_t *fn, uint16_t mod,
                          const velo_ast_node_t *st,
                          const velo_ast_node_t *call, const char *hdest)
{
    /* ONE slot, as in emit_async_call_subst_open. */
    assert(cg->call_subst_node == NULL);
    cg->call_subst_node = call;
    cg->call_subst_name = hdest;
    cx_push(cg, fn, lower_native_stmt(cg, mod, st));
    emit_async_call_subst_close(cg);
}

/* Park on @p call's future @p futnm (already spawned or dispatched) into a
 * fresh temp of the CALL's own type (emit_async_call_temp) and return the
 * temp's name. */
static const char *
emit_async_call_park_temp(cg_t *cg, cx_node_t *fn, uint16_t mod,
                          const velo_ast_node_t *task,
                          const velo_ast_node_t *call, const char *futnm,
                          uint32_t futnl, const local_set_t *all, int *state,
                          bool registry_park)
{
    const char *hdest = emit_async_call_temp(cg, fn, mod, call);
    emit_async_call_temp_park(cg, fn, mod, task, call, hdest, futnm, futnl, all,
                              state, registry_park);
    return hdest;
}

/* @ref emit_async_call_park_bind (codegen_async_internal.h). */
void
emit_async_call_park_bind(cg_t *cg, cx_node_t *fn, uint16_t mod,
                          const velo_ast_node_t *task,
                          const velo_ast_node_t *st, const char *nm,
                          uint32_t nl, const velo_ast_node_t *call,
                          const char *futnm, uint32_t futnl,
                          const local_set_t *all, int *state)
{
    bool registry_park = node_is_complex_extern_call(cg, mod, call);
    if (!async_call_bind_converts(st, call)) {
        emit_async_await_park_named(cg, fn, mod, task, st, nm, nl, futnm, futnl,
                                    all, state, registry_park, call,
                                    CG_AWAIT_SYNC_CALL);
        return;
    }
    if (registry_park && ctype_of(call) == CT_STRUCT) {
        cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                "internal: a complex @extern's struct result bound to a name "
                "of another type reached the emitter (async_call_bind_type_ok "
                "declines it)");
        return;
    }
    const char *hdest = emit_async_call_park_temp(
        cg, fn, mod, task, call, futnm, futnl, all, state, registry_park);
    emit_async_call_temp_bind(cg, fn, mod, st, call, hdest);
}

/* Spawn + park a hoisted sync call to a PARKING velo task. With @p dest_out
 * NULL: a bare DISCARDED `f(...)` statement (through
 * emit_async_discard_call). With @p dest_out non-NULL (through
 * emit_async_call_subst_open): an `if` condition / `return` value — the
 * result is parked into a fresh `velo__hcall<N>` temp whose name is handed
 * back, and @p st is the IF or RETURN node. The discard case: a whole result
 * thrown away, admitted by
 * hoisted_async_call_ok (whose own doc names every reader). ONE shape: every
 * admitted result (int/struct/errunion/string/…, and a `-> None` callee
 * too, as ctype_of never says CT_VOID for a call) is declared
 * into an anonymous temp with NO INITIALISER -- the identical
 *     declare-then-fill-then-`(void)`-cast shape emit_goto_match_subject
 *     uses for its own hoisted subject, through the SAME two-callers-one-body
 *     await park (emit_async_await_park_into), so the three spellings of
 *     "spawn a parking callee and read its result" (a binding, a match
 *     subject, a discarded statement) cannot lower the payload differently.
 *
 * @p st is the EXPR_STMT (or IF/RETURN) node; @p st->a is the call.
 * hoisted_async_call_ok admits an IDENT callee (a flat task) OR a dotted one
 * (a struct method, a protocol dispatch, a module member) — so a dotted
 * form DOES reach here (a future temp keyed on the bare callee NAME alone would
 * collide: a free task `g` and a struct method `g` produce the identical
 * `callee->text`, putting two unrelated declarations on one struct field).
 * inline_discard_call_key folds in this statement's own source position so
 * the two can never collide; see its doc for the full argument. Shared by
 * BOTH dispatch loops (emit_async_branch's nested EXPR_STMT arm and
 * emit_native_async_run's top-level one) for the same reason every other
 * multi-site park emitter here is one function: two inline copies of "spawn
 * + discard-read" is the drift class this file's named predicates exist to
 * prevent. */
static void
emit_async_hoist_call(cg_t *cg, cx_node_t *fn, uint16_t mod,
                      const velo_ast_node_t *task, const velo_ast_node_t *st,
                      const local_set_t *all, int *state, const char **dest_out)
{
    const velo_ast_node_t *call = st->a;
    const velo_ast_node_t *callee = call->a;
    char key[CG_FOR_TEMP_NAME_MAX];
    int km =
        inline_discard_call_key(cg, mod, task->b, callee, st, key, sizeof key);
    char ftmp[CG_FOR_TEMP_NAME_MAX];
    int m = (km > 0 && (size_t)km < sizeof key)
                ? inline_spawn_future_name(key, (uint32_t)km, ftmp, sizeof ftmp)
                : -1;
    if (m <= 0 || (size_t)m >= sizeof ftmp) {
        cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                "a discarded call's future temp name is too long");
        return;
    }
    const char *fdup = cx_intern(cg, ftmp, (uint32_t)m);
    cx_push(cg, fn,
            lower_native_async_call_root(cg, mod, call, fdup, (uint32_t)m));
    cg_ctype_t rct = ctype_of(call);
    if (dest_out != NULL) {
        *dest_out = emit_async_call_park_temp(cg, fn, mod, task, call, fdup,
                                              (uint32_t)m, all, state,
                                              /*registry_park=*/false);
        return;
    }
    /* No CT_VOID arm: ctype_of never answers CT_VOID for a call node (a
     * None rtype maps to CT_OTHER; only task_ret_ctype maps None to
     * CT_VOID), so a `-> None` callee's discarded call takes the typed-temp
     * park below (sync_call_async_fault_discarded_none). The bare-None
     * discard park is reached only through the two GIR1 dispatch sites. */
    /* discard_seq, not match_seq: a discarded call's temp is never a match
     * subject and must not collide with one nested in the SAME statement
     * (e.g. an arg expression containing a park-free match) -- a dedicated
     * counter is the same discipline match_seq itself follows, one purpose
     * per counter. 13 chars + at most 10 digits of a uint32_t + NUL = 24 <=
     * 32, so this cannot truncate. */
    unsigned did = cg->discard_seq++;
    char dbuf[32];
    int dn = snprintf(dbuf, sizeof dbuf, "velo__discard%u", did);
    uint32_t dlen = (dn > 0 && (size_t)dn < sizeof dbuf) ? (uint32_t)dn : 0;
    /* cx_text BORROWS; the park emitter holds the pointer until the tree is
     * written, so the name has to outlive this frame. */
    const char *dest = cx_intern(cg, dbuf, dlen);
    const velo_ast_node_t *sdecl = nominal_decl(call->rtype);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn,
            cx_delegate2(cg, cx_emit_native_type, mod, sdecl, NULL, call->rtype,
                         (int)rct, NULL));
    cx_push(cg, fn, cx_textf(cg, "%s;\n", dest));
    emit_async_await_park_into(
        cg, fn, mod, task, dest, /*bind=*/NULL, /*nm=*/NULL,
        /*nl=*/0, rct, sdecl, call->rtype, fdup, (uint32_t)m, all, state,
        /*registry_park=*/false, call, CG_AWAIT_SYNC_CALL);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_textf(cg, "(void)%s;\n", dest));
}

/* The bare discarded `f(...)` statement: emit_async_hoist_call
 * with no destination wanted. */
void
emit_async_discard_call(cg_t *cg, cx_node_t *fn, uint16_t mod,
                        const velo_ast_node_t *task, const velo_ast_node_t *st,
                        const local_set_t *all, int *state)
{
    emit_async_hoist_call(cg, fn, mod, task, st, all, state, NULL);
}

/* an `if`/`elif` whose CONDITION or a `return` whose VALUE is a
 * sync call to a parking task (hoisted_async_call_ok on @p st): spawn it and
 * park on it into a fresh `velo__hcall<N>` temp right HERE — the statement's
 * own park point, after whatever precedes it and before the statement reads
 * anything — then open the call_subst seam so the statement's ordinary
 * lowering reads the temp for that call node. The temp needs no persistence:
 * the resume re-enters at the park and the statement reads it in that same
 * re-entry (emit_goto_match_subject's argument). Returns whether it hoisted;
 * the caller closes the seam with emit_async_call_subst_close. */
bool
emit_async_call_subst_open(cg_t *cg, cx_node_t *fn, uint16_t mod,
                           const velo_ast_node_t *task,
                           const velo_ast_node_t *st, const local_set_t *all,
                           int *state)
{
    if ((st->kind != VELO_AST_IF && st->kind != VELO_AST_RETURN) ||
        !hoisted_async_call_ok(cg, mod, st)) {
        return false;
    }
    if (state == NULL || task == NULL) {
        cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                "a hoisted call has no resume state here");
        return false;
    }
    const char *dest = NULL;
    emit_async_hoist_call(cg, fn, mod, task, st, all, state, &dest);
    /* ONE slot: a nested hoist would overwrite it — loud, not silent. */
    assert(cg->call_subst_node == NULL);
    cg->call_subst_node = st->a;
    cg->call_subst_name = dest;
    return true;
}

void
emit_async_call_subst_close(cg_t *cg)
{
    cg->call_subst_node = NULL;
    cg->call_subst_name = NULL;
}

/* Emit `<name> = await <future>` for a bare-name future (the two-statement `f =
 * spawn X; name = await f`): `rhs` is the VELO_AST_AWAIT node, rhs->a the
 * future IDENT. Shared by the Domain-body walker and the if/loop branch walker
 * so an await in control flow lowers identically to a top-of-Domain await. */
void
emit_async_await_park(cg_t *cg, cx_node_t *fn, uint16_t mod,
                      const velo_ast_node_t *task, const velo_ast_node_t *bind,
                      const char *nm, uint32_t nl, const velo_ast_node_t *rhs,
                      const local_set_t *all, int *state)
{
    emit_async_await_park_named(cg, fn, mod, task, bind, nm, nl, rhs->a->text,
                                rhs->a->text_len, all, state,
                                /*registry_park=*/false, /*call=the AWAIT=*/rhs,
                                CG_AWAIT_EXPLICIT);
}

/* Emit an INLINE `<name> = await (spawn X inside d)`: mint the spawn's result
 * future into a synthetic persisted temp (inline_spawn_future_name — the same
 * name collect_spawn_futures/collect_async_locals fielded as a velo_future_t*),
 * then park on it into `name`. Equivalent to the two-statement `<tmp> = spawn
 * X; name = await <tmp>`, but with no source future name. */
void
emit_async_inline_await_spawn(cg_t *cg, cx_node_t *fn, uint16_t mod,
                              const velo_ast_node_t *task,
                              const velo_ast_node_t *bind, const char *nm,
                              uint32_t nl, const velo_ast_node_t *rhs,
                              const local_set_t *all, int *state)
{
    char ftmp[CG_FOR_TEMP_NAME_MAX];
    /* m is always in range: the base is clamped to CG_FOR_TEMP_BASE_MAX-1 and
     * the "fut" role fits VELO_MANGLE_ROLE_MAX, so the name never truncates
     * (collect_spawn_futures guards the same call defensively). */
    int m = inline_spawn_future_name(nm, nl, ftmp, sizeof ftmp);
    /* lower_native_async_spawn + emit_async_await_park_named BORROW the name
     * pointer (cx_ident), so it must outlive the render — the stack ftmp would
     * dangle. Intern it once and share. */
    const char *fdup = cx_intern(cg, ftmp, (uint32_t)m);
    cx_push(cg, fn,
            lower_native_async_spawn(cg, mod, rhs->a, fdup, (uint32_t)m));
    emit_async_await_park_named(cg, fn, mod, task, bind, nm, nl, fdup,
                                (uint32_t)m, all, state,
                                /*registry_park=*/false,
                                /*call=the AWAIT=*/rhs, CG_AWAIT_EXPLICIT);
}

/* Emit a COMPOUND-assign await `target += await X` / `target -= await X` (gated
 * scalar-only). [If X is an inline spawn, mint its future into a synthetic
 * persisted temp — keyed on the TARGET name — and spawn into it.] Park on the
 * future, then read the result into a TRANSIENT scalar temp scoped to a `{ }`
 * block and apply the op to the target. The temp needs no persistence: it is
 * read after the park and consumed immediately, never crossing another park, so
 * the resume goto lands at the label BEFORE its (closed) block. */
void
emit_async_compound_await(cg_t *cg, cx_node_t *fn, uint16_t mod,
                          const velo_ast_node_t *task,
                          const velo_ast_node_t *st, const local_set_t *all,
                          int *state)
{
    /* Decode rather than reading st->a / st->b by hand. The gate
     * (domain_compound_await_ok) validates through compound_await_decode and
     * only then guarantees await_node->a is non-NULL, so re-deriving the two
     * halves here quietly assumed the decoder maps onto exactly those fields —
     * true today, and nothing local said so. clang-analyzer flagged the
     * resulting unproven deref; the fix is to use the same decoder the gate
     * used, and to fail loudly rather than lower a shape it rejects. */
    const velo_ast_node_t *target = NULL;
    const velo_ast_node_t *await_node = NULL;
    if (!compound_await_decode(st, &target, &await_node) ||
        await_node->a == NULL) {
        cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                "internal: compound await did not decode");
        return;
    }
    const velo_ast_node_t *fo = await_node->a;
    const char *futnm;
    uint32_t futnl;
    if (fo->kind == VELO_AST_SPAWN) {
        char ftmp[CG_FOR_TEMP_NAME_MAX];
        int m = inline_spawn_future_name(target->text, target->text_len, ftmp,
                                         sizeof ftmp);
        /* Interned — the borrowing emitters must outlive the stack buffer (see
         * emit_async_inline_await_spawn). */
        futnm = cx_intern(cg, ftmp, (uint32_t)m);
        futnl = (uint32_t)m;
        cx_push(cg, fn, lower_native_async_spawn(cg, mod, fo, futnm, futnl));
    } else {
        futnm = fo->text;
        futnl = fo->text_len;
    }
    emit_await_park_prologue(cg, fn, mod, task, futnm, futnl, all, state,
                             /*registry_park=*/false,
                             /*call=the AWAIT=*/await_node, CG_AWAIT_EXPLICIT);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "{ "));
    cx_push(cg, fn,
            cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL, NULL,
                         (int)ctype_of(await_node), NULL));
    cx_push(cg, fn, cx_text(cg, "velo__caw; velo_future_get("));
    cx_push(cg, fn, cx_ident(cg, futnm, futnl));
    cx_push(cg, fn, cx_text(cg, ", &velo__caw, sizeof velo__caw); "));
    /* The target is a READ of the identity the name holds:
     * its frame member by its stamp, like any `+=` target. */
    cx_push(cg, fn, cg_alloc_use_ident(cg, target));
    if (cg_assign_int_wraps(st, ctype_of(target))) {
        /* an int target wraps through the helper. */
        cx_push(cg, fn, cx_textf(cg, " = %s(", cg_int_wrap_fn(st->op)));
        cx_push(cg, fn, cg_alloc_use_ident(cg, target));
        cx_push(cg, fn, cx_text(cg, ", velo__caw); }\n"));
    } else {
        cx_push(cg, fn,
                cx_text(cg, st->op == VELO_TOK_PLUSEQ ? " += " : " -= "));
        cx_push(cg, fn, cx_text(cg, "velo__caw; }\n"));
    }
    emit_await_future_recycle(cg, fn, task, futnm, futnl);
}

/* Lower an await-EXPRESSION statement (`r = r + await h`, the MULTI form
 * `r = await a + await b`, `match await h:` — stmt_await_expr_decode's
 * shapes, vetted by domain_await_expr_ok): park on each named future in
 * SOURCE ORDER (the VM's evaluation order), reading every value but the
 * last into a typed transient that SPILLS into its persisted
 * velo__xaw_slots entry — the union member by ctype, float on velo__f,
 * every other admitted scalar (int64_t)-cast on velo__i — because it must
 * survive the later parks. After the LAST park, each earlier slot is
 * restored into a typed local and the whole original statement lowers ONCE
 * with every AWAIT node substituted (cg->await_subst_*, consumed by
 * lower_native_expr's AWAIT arm): the ASSIGN and print() forms through the
 * ordinary sync path (lower_native_stmt — no arm bodies, so no
 * escape/loop-ctrl to thread), the MATCH form through emit_async_match (its
 * arms may now hold a `return`/`fail`/`!` or a break/continue, exactly as an
 * ordinary park-bearing match's do, since domain_await_expr_ok admits the
 * same domain_branch_ok-vetted shape and the substitution is transparent to
 * whichever walker reads the subject). Evaluation-order safety is the
 * GATE's job (expr_park_order_insensitive): everything around the awaits
 * evaluates after the parks here where the VM evaluates left parts before
 * each, so only park-order-insensitive parts are admitted. The
 * emit_await_future_recycle calls mirror the single-form tail for symmetry,
 * but note they are structural no-ops today: expression-position awaits are
 * not in future_slot_census's recycle set (root awaits only) — review-
 * measured, and the reason the gate's duplicate-future rule is
 * conservatism rather than a divergence fence. */
void
emit_async_await_expr_stmt(cg_t *cg, cx_node_t *fn, uint16_t mod,
                           const velo_ast_node_t *task,
                           const velo_ast_node_t *st, const local_set_t *all,
                           int *state, int *if_seq, const loop_ctx_t *lctx)
{
    if (!stmt_await_expr_decode(st)) {
        cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                "internal: await expression did not decode");
        return;
    }
    const velo_ast_node_t *expr = stmt_await_expr_of(st);
    const velo_ast_node_t *aws[VELO_CG_MAX_EXPR_AWAITS];
    int naw = node_collect_awaits(expr, aws, VELO_CG_MAX_EXPR_AWAITS);
    if (naw < 1 || !await_expr_count_ok(naw)) {
        cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                "internal: await count outside the gate's ceiling");
        return;
    }
    for (int i = 0; i < naw; i++) {
        if (!await_names_future(aws[i])) {
            cg_fail(cg, st, VELO_CG_UNSUPPORTED,
                    "internal: await expression did not decode");
            return;
        }
    }
    /* EVERY await but the LAST: park (in source order — the VM's), read
     * into a typed transient, spill into the persisted slot (the union
     * member by ctype: float rides velo__f, every other admitted scalar
     * velo__i). The slot array is emitted from the same census
     * (task_expr_await_slots); the recycle call mirrors the single form
     * (a structural no-op here — see the function doc). */
    /* INVARIANT (T-BOOL review): the `sizeof velo__xaw{,r}` reads below
     * are safe for a CT_BOOL transient ONLY because an 8-byte bool
     * payload has exactly one producer — the extern-complex trampoline —
     * and a complex extern is BINDING-position-only (the S7b call-shape
     * fence), so its future never gets a name an await-expression can
     * reference; every bool future reaching here is a velo task's 1-byte
     * fulfil, which sizeof reads exactly. Widening the S7b fence to
     * expression positions must route these reads through
     * emit_await_get_bool (the width-agnostic form) in the same commit. */
    for (int i = 0; i + 1 < naw; i++) {
        const char *fnm = aws[i]->a->text;
        uint32_t fnl = aws[i]->a->text_len;
        bool isf = ctype_of(aws[i]) == CT_FLOAT;
        emit_await_park_prologue(cg, fn, mod, task, fnm, fnl, all, state,
                                 /*registry_park=*/false,
                                 /*call=the AWAIT=*/aws[i], CG_AWAIT_EXPLICIT);
        cx_push(cg, fn, cx_indent(cg));
        cx_push(cg, fn, cx_text(cg, "{ "));
        cx_push(cg, fn,
                cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL, NULL,
                             (int)ctype_of(aws[i]), NULL));
        cx_push(cg, fn, cx_text(cg, "velo__xawr; velo_future_get("));
        cx_push(cg, fn, cx_ident(cg, fnm, fnl));
        cx_push(cg, fn, cx_text(cg, ", &velo__xawr, sizeof velo__xawr); "));
        cx_push(cg, fn,
                cx_textf(cg,
                         "velo__t->velo__xaw_slots[%d].velo__%s = "
                         "%svelo__xawr; }\n",
                         i, isf ? "f" : "i", isf ? "" : "(int64_t)"));
        emit_await_future_recycle(cg, fn, task, fnm, fnl);
    }
    /* The LAST await: park, read into the stack transient, then lower the
     * WHOLE statement once with every await substituted — the earlier ones
     * restored from their slots into typed locals first, so no cast
     * spelling ever reaches the substituted expression. */
    const velo_ast_node_t *last = aws[naw - 1];
    const char *futnm = last->a->text;
    uint32_t futnl = last->a->text_len;
    emit_await_park_prologue(cg, fn, mod, task, futnm, futnl, all, state,
                             /*registry_park=*/false,
                             /*call=the AWAIT=*/last, CG_AWAIT_EXPLICIT);
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "{ "));
    for (int i = 0; i + 1 < naw; i++) {
        bool isf = ctype_of(aws[i]) == CT_FLOAT;
        cx_push(cg, fn,
                cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL, NULL,
                             (int)ctype_of(aws[i]), NULL));
        cx_push(cg, fn,
                cx_textf(cg,
                         "velo__xaw%d = velo__t->velo__xaw_slots[%d]"
                         ".velo__%s; ",
                         i, i, isf ? "f" : "i"));
    }
    /* The same sizeof-read invariant as the loop above: safe for a bool
     * transient only while complex externs stay binding-position-only. */
    cx_push(cg, fn,
            cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL, NULL,
                         (int)ctype_of(last), NULL));
    cx_push(cg, fn, cx_text(cg, "velo__xaw; velo_future_get("));
    cx_push(cg, fn, cx_ident(cg, futnm, futnl));
    cx_push(cg, fn, cx_text(cg, ", &velo__xaw, sizeof velo__xaw);\n"));
    cg->indent++;
    for (int i = 0; i + 1 < naw; i++) {
        char snm[16];
        int sn = snprintf(snm, sizeof snm, "velo__xaw%d", i);
        cg->await_subst_nodes[i] = aws[i];
        cg->await_subst_names[i] = cx_intern(cg, snm, (uint32_t)sn);
    }
    cg->await_subst_nodes[naw - 1] = last;
    cg->await_subst_names[naw - 1] = "velo__xaw";
    cg->n_await_subst = naw;
    if (st->kind == VELO_AST_MATCH) {
        /* the async walker, not the sync one — an arm may hold
         * an escape or a loop break/continue now, and only emit_async_match
         * knows how to join/thread those. Its own subject eval reads st->a
         * through the same lower_native_expr AWAIT substitution just
         * primed above, so the transient is consumed identically either
         * way. */
        emit_async_match(cg, fn, mod, task, st, all, state, if_seq, lctx);
    } else {
        cx_push(cg, fn, lower_native_stmt(cg, mod, st));
    }
    cg->n_await_subst = 0;
    cg->indent--;
    cx_push(cg, fn, cx_indent(cg));
    cx_push(cg, fn, cx_text(cg, "}\n"));
    emit_await_future_recycle(cg, fn, task, futnm, futnl);
}
