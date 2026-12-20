/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

#include "velo/lang/ast_roundtrip.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/config.h"           /* VELO_CONFIG_MACRO_FUEL */
#include "velo/lang/cgexport.h"    /* the bridge leg's velo_export_arena_t */
#include "velo/lang/exportvalue.h" /* the census pass's TaskDecl mirror */
#include "velo/lang/lexer.h"
#include "velo/lang/list.h"
#include "velo/lang/parser.h"
#include "velo/lang/passes/opaque_census.gen.h" /* the velo census pass */
#include "velo/lang/string.h"
#include "velo/lang/struct.h"
#include "velo/lang/vm.h" /* the print leg's velo_lang_macro_run */
#include "velo/text_out.h"

/* ---- structural equality -------------------------------------------------
 *
 * See ast_roundtrip.h's own header comment for the exact contract (ignore
 * position; ignore `aux` on CALL/ATTR only). Mirrors
 * tests/unit/test_lang_astvalue.c's own assert_ast_eq, generalised to
 * return a bool + a reason instead of asserting, and to carry the CALL/ATTR
 * `aux` exemption that file never needed (its fragments are parsed but
 * never type-checked, so their `aux` is never checker-stamped either side).
 */

/* `node->flag` carries a REAL, kind-specific semantic bit on far more kinds
 * than one might assume: past
 * the five curated ones already excluded below (TASK_DECL's async marker,
 * PARAM's `mut` marker, BOOL's literal value, FOR/WHILE's `coop` marker),
 * `flag` is ALSO: LET's `mut` marker (parser.c:1916, curated as
 * Let.mutable -- astvalue_reflect.c's reflect_stmt/reify_stmt_impl read and
 * write it directly), DEFER's errdefer bit, IMPORT's dotted-import bit,
 * META_QUOTE's block-vs-expression form, a refinement MATCH pattern's
 * already-spliced idempotency mark, a `with Domain(isolate=...)`'s checker-
 * copied isolate bit, and the CALL method-rewrite marker the checker sets
 * in place on an already-checked tree (typecheck_sig_call.c's splice_method_
 * receiver). An earlier cut of this predicate tolerated a dropped `flag` on
 * every kind BUT the five curated ones, on the false premise that anything
 * else could only be the f-string lint-only provenance marker
 * (parser.c's parse_fstring: `expr->flag = true`, consumed only by the dead-
 * string lint) -- which silently hid a real regression on any of the kinds
 * just listed (a planted `n->flag = false` in the LET reify left the census
 * green).
 *
 * The provenance marker has exactly two possible ROOT kinds in practice,
 * because only `STRING` and a string-concatenation `BINARY` (op `+`) are
 * the shapes an f-string actually desugars its root expression into
 * (parser.c's parse_fstring) -- and neither curates `flag` at all
 * (astvalue_reflect.c's reflect_expr: `Str`/`Binary` carry no flag field), so a
 * true-to-false drop on exactly one of THESE two kinds can only be this
 * marker, never a dropped semantic bit. This is now an ALLOW-LIST on that
 * basis, not an exclude-list: every kind outside it (LET included) compares
 * `flag` strictly. */
static bool
node_pair_is_fstring_provenance(const velo_ast_node_t *a,
                                const velo_ast_node_t *b)
{
    bool fstring_root_kind =
        a->kind == VELO_AST_STRING ||
        (a->kind == VELO_AST_BINARY && a->op == VELO_TOK_PLUS);
    return fstring_root_kind && a->kind == b->kind && a->flag && !b->flag;
}

/* An `assert`'s desugared condition is a `not` UNARY whose `flag` names it so
 * in the checker's diagnostic (parse_assert, parser_stmt.c); it changes only a
 * message's wording, and `Unary` (ast.velo) curates no such field, so a reify
 * mints it clear. Counted as declined, original-set / reified-clear only. */
static bool
node_pair_is_assert_provenance(const velo_ast_node_t *a,
                               const velo_ast_node_t *b)
{
    return a->kind == VELO_AST_UNARY && b->kind == VELO_AST_UNARY &&
           a->op == VELO_TOK_KW_NOT && a->flag && !b->flag;
}

/* A CALL's `flag` is CHECKER-WRITTEN on an already-checked tree
 * (splice_method_receiver, typecheck_sig_call.c): a method call `recv.m(args)`
 * is rewritten in place into the free-function form and `flag` set to mark the
 * rewrite, so the free-call path does not re-reject it on a later re-check.
 * `Call` (ast.velo) curates no such field -- there is nothing in the
 * reflected value a reify could read it back from, same reason `aux` is
 * exempted on CALL/ATTR just above the one call site that reads this. Every
 * OTHER kind's `flag` is compared normally, including a CALL that was never
 * rewritten (both sides `false`, so this predicate is a no-op for it). */
static bool
node_pair_is_call_rewrite_flag(const velo_ast_node_t *a,
                               const velo_ast_node_t *b)
{
    return a->kind == VELO_AST_CALL && b->kind == VELO_AST_CALL;
}

/* A MATCH's and a WITH's `flag` are CHECKER-WRITTEN too (ast.h: MATCH's by
 * enum_match_is_total when the arms cover every member of a non-`@flags`
 * enum subject; WITH's is the checker's copy of a literal `isolate=`), and
 * neither `Match` nor `With` (ast.velo) curates such a field --
 * a re-check of the reified tree recomputes both from what does round-trip
 * (the arms; the `isolate` expression). Only the original-set /
 * reified-clear direction is tolerated: a fresh reify never SETS either, so
 * the opposite direction would be a real reify bug. */
static bool
node_pair_is_checker_flag(const velo_ast_node_t *a, const velo_ast_node_t *b)
{
    return (a->kind == VELO_AST_MATCH || a->kind == VELO_AST_WITH) &&
           b->kind == a->kind && a->flag && !b->flag;
}

/* A FUNC_TYPE's `aux` is its `mut` parameter positions (`(mut T) -> R`,
 * -1 = none). The `ast` module's `Type` (ast.velo) curates
 * no field for them, so a reify mints -1. KNOWN GAP, counted as DECLINED
 * (never silently absorbed): a macro that reifies such a type loses the
 * `mut`, which is CONSERVATIVE (a task with a `mut` parameter does not
 * fit it; a call through it is not wrongly admitted). Closing it needs a
 * curated per-position field (naming-freeze review). Only the
 * original-set / reified-unset direction is tolerated. */
static bool
node_pair_is_func_type_mut(const velo_ast_node_t *a, const velo_ast_node_t *b)
{
    return a->kind == VELO_AST_FUNC_TYPE && b->kind == VELO_AST_FUNC_TYPE &&
           a->aux > 0 && b->aux < 0;
}

/* PRINT LEG ONLY (`compare_pos == false`): an IDENT's `flag` is the pinned-
 * builtin mark, which the curated `Ident.builtin` now carries
 * through reflect and reify -- but printed SOURCE cannot spell
 * it, so the re-parsed side of the print leg reads it clear. The reified side
 * carrying it is correct; counted as tolerated, never silently absorbed. The
 * primary leg compares original against reified and gets no such tolerance: a
 * dropped pin there is a real reify bug. */
static bool
node_pair_is_print_unspellable_pin(const velo_ast_node_t *a,
                                   const velo_ast_node_t *b)
{
    return a->kind == VELO_AST_IDENT && b->kind == VELO_AST_IDENT && a->flag &&
           !b->flag;
}

/* A BARE, unbracketed `Array` extent (`Array[F32, 8]`'s `8`) is a
 * documented gap (astvalue_reflect.c's own
 * reflect_type doc: "`Array[F32, 8]` still reifies to a bogus `Type('8',
 * [])`, unfixed by this slice: a separate, pre-existing gap" -- predating
 * S2 entirely, found again here only because this sweep is the first thing
 * to walk every bracket in the corpus). `reflect_type` reads the bare INT
 * literal as if it were a nested TYPE (its digit text becomes a bogus
 * type NAME), so it reifies back as a `TYPE` node carrying the same digits
 * -- recognisable exactly by that: a `kind` mismatch from INT to TYPE whose
 * `text` is identical. Declined, not fixed, here: the real fix is a
 * `Type` field for a bare extent (`extents` only covers a BRACKETED
 * `[...]` shape list, by design -- see `Type.extents`'s own doc on why the
 * two are not the same spelling), which is new surface, not a reflect/reify
 * bug in the existing one. Checked and tolerated INLINE at the `kind`
 * comparison below, for the identical reason `node_pair_is_fstring_
 * provenance` is: a task-wide decline would hide a later, real mismatch. */
static bool
node_pair_is_bare_array_extent(const velo_ast_node_t *a,
                               const velo_ast_node_t *b)
{
    return a->kind == VELO_AST_INT && b->kind == VELO_AST_TYPE &&
           a->text_len == b->text_len &&
           (a->text_len == 0 || memcmp(a->text, b->text, a->text_len) == 0);
}

/* A SPELLED type annotation's module qualifier: the checker writes a type it
 * spells (type_to_annotation: `@typeof`, a monomorphized clone, a store's
 * value-first temporary) qualified by an IDENT it resolves by module id
 * (mono_clone), where a written dotted type has a TYPE; reflect_type reads
 * both as the one `qualifier`, which reifies as the written TYPE. The same
 * name either way, so it is declined, not failed, inline at the `kind`
 * comparison as node_pair_is_bare_array_extent is. */
static bool
node_pair_is_spelled_qualifier(const velo_ast_node_t *a,
                               const velo_ast_node_t *b)
{
    return a->kind == VELO_AST_IDENT && a->mono_clone &&
           b->kind == VELO_AST_TYPE && a->text_len == b->text_len &&
           (a->text_len == 0 || memcmp(a->text, b->text, a->text_len) == 0);
}

/* Whether `k`'s position is comparable at all. Every curated
 * `Expr`/`Stmt` member now carries its own `pos: List[SourcePos]` field, and
 * reify restores it (astvalue_reflect.c's `astval_reflect_pos` and
 * astvalue_reify.c's `reify_apply_pos`), so a round-tripped node of one of
 * those kinds should report the SAME line/col/mod_id as the original -- a
 * mismatch there is a real reify bug. A handful of kinds are reached through a
 * DIFFERENT reflect/reify path that was never given a `pos` field and, by
 * design, keeps minting at the invocation's own anchor (astvalue_reflect.c's
 * reflect_type/reflect_param_list_
 * from/reflect_field_list_from/reflect_meta_list_from and their reify
 * twins, plus reify_taskdecl itself): a TYPE annotation (including its
 * FUNC_TYPE/ERRUNION_TYPE/OPTIONAL_TYPE cousins), a PARAM/FIELD/KWARG/META, or
 * a declaration node. Comparing position there would fail on every program in
 * the corpus for a gap this slice never promised to close -- Opaque needs no
 * such exemption, since it always reifies to a byte-for-byte clone of the
 * original node (its own line/col/mod_id included) regardless of kind. */
static bool
node_kind_position_comparable(velo_ast_kind_t k)
{
    switch (k) {
    case VELO_AST_TYPE:
    case VELO_AST_FUNC_TYPE:
    case VELO_AST_ERRUNION_TYPE:
    case VELO_AST_OPTIONAL_TYPE:
    case VELO_AST_PARAM:
    case VELO_AST_FIELD:
    case VELO_AST_KWARG:
    case VELO_AST_META:
    case VELO_AST_STRUCT_DECL:
    case VELO_AST_TASK_DECL:
    /* VELO_AST_BLOCK is a pure syntactic CONTAINER, never itself a fault
     * site or a debugger stop (codegen's own BLOCK arm just lowers its
     * children in a scoped sub-sequence -- lower_block_stmts_scoped -- a
     * fault always blames the STATEMENT inside, never the block around
     * it). A TASK_DECL's own top-level body block (`node->b`) also has
     * nowhere to carry a position even in principle: `TaskDecl.body` is a
     * plain `List[Stmt]` (astvalue_reflect.c's reflect_stmt_list_from reflects
     * `node->b->items`, never `node->b` itself), so reify_taskdecl always
     * MINTS a fresh wrapper at the invocation's own anchor -- there is no
     * curated value a real position could have been read off of, so
     * comparing it would fail universally rather than find a bug. A
     * NESTED Block statement (the `with <file> as f:` desugar) still
     * reifies through the ordinary reify_stmt path and so still CARRIES
     * its own real position via `pos` -- this exemption is only about
     * comparing that position, which no reader of a Block ever needs. */
    case VELO_AST_BLOCK:
        return false;
    default:
        return true;
    }
}

/* One step of the comparison's worklist. A PAIR compares two nodes' own
 * fields and queues the rest; the other steps are the checks the comparison
 * makes BETWEEN subtrees (a child's presence is tested only once the
 * previous child's subtree matched), so the first mismatch reported is the
 * one a recursive walk would have reported. */
typedef enum {
    NE_PAIR,      /* compare two nodes (either may be NULL) */
    NE_IF_BRANCH, /* an IF's else branch: see if_branch_unwrap */
    NE_BRACKET,   /* a TYPE's bracket list: see type_bracket_list_ok */
    NE_POS,       /* the pair's positions */
    NE_PRES_A,    /* `a` present on both or neither, then compare it */
    NE_PRES_B,    /* the same for `b` */
    NE_PRES_C,    /* the same for `c` */
    NE_TPARAMS,   /* a TASK_DECL's `c`, its type parameters: by name */
    NE_ITEMS      /* `items` arity, then compare each */
} ne_step_t;

typedef struct {
    ne_step_t step;
    const velo_ast_node_t *a;
    const velo_ast_node_t *b;
} ne_item_t;

/* The comparison's outputs and options, and its worklist. */
typedef struct {
    const velo_ast_node_t **mismatch_a;
    const velo_ast_node_t **mismatch_b;
    const char **reason;
    size_t *declined;
    size_t *bare_extent_declined;
    bool compare_pos;
    uint16_t fallback_mod;
    ne_item_t *v;
    size_t n;
    size_t cap;
    bool oom;
} ne_t;

static void
ne_push(ne_t *ne, ne_step_t step, const velo_ast_node_t *a,
        const velo_ast_node_t *b)
{
    if (ne->n == ne->cap) {
        size_t ncap = ne->cap == 0 ? 64 : ne->cap * 2;
        ne_item_t *grown = realloc(ne->v, ncap * sizeof *grown);
        if (grown == NULL) {
            ne->oom = true;
            return;
        }
        ne->v = grown;
        ne->cap = ncap;
    }
    ne->v[ne->n++] = (ne_item_t){step, a, b};
}

/* Record the mismatch at @p a / @p b; always false. */
static bool
ne_fail(ne_t *ne, const velo_ast_node_t *a, const velo_ast_node_t *b,
        const char *why)
{
    if (ne->mismatch_a != NULL) {
        *ne->mismatch_a = a;
    }
    if (ne->mismatch_b != NULL) {
        *ne->mismatch_b = b;
    }
    if (ne->reason != NULL) {
        *ne->reason = why;
    }
    return false;
}

static void
ne_count_declined(ne_t *ne)
{
    if (ne->declined != NULL) {
        (*ne->declined)++;
    }
}

/* A PAIR's own fields: false (after ne_fail) on a mismatch. Sets @p *leaf
 * when the pair matched as a whole and nothing under it is compared. */
static bool
ne_pair_fields(ne_t *ne, const velo_ast_node_t *a, const velo_ast_node_t *b,
               bool *leaf)
{
    *leaf = false;
    if (a->kind != b->kind) {
        if (node_pair_is_bare_array_extent(a, b)) {
            ne_count_declined(ne);
            if (ne->bare_extent_declined != NULL) {
                (*ne->bare_extent_declined)++;
            }
            *leaf = true; /* nothing further to compare on this pair */
            return true;
        }
        if (node_pair_is_spelled_qualifier(a, b)) {
            ne_count_declined(ne);
            *leaf = true;
            return true;
        }
        return ne_fail(ne, a, b, "kind");
    }
    /* A lowered `time.sleep(d)` park's `text` is the qualifier written
     * (velo_ast_lower_time_sleep), read only by the checker's hide check:
     * `ast.Sleep` is the park, so a reified one has none. */
    if (a->kind != VELO_AST_SLEEP &&
        (a->text_len != b->text_len ||
         (a->text_len > 0 && memcmp(a->text, b->text, a->text_len) != 0))) {
        return ne_fail(ne, a, b, "text");
    }
    if (a->op != b->op) {
        return ne_fail(ne, a, b, "op");
    }
    if (a->flag != b->flag && !node_pair_is_call_rewrite_flag(a, b) &&
        !node_pair_is_checker_flag(a, b)) {
        if (node_pair_is_fstring_provenance(a, b) ||
            node_pair_is_assert_provenance(a, b) ||
            (!ne->compare_pos && node_pair_is_print_unspellable_pin(a, b))) {
            ne_count_declined(ne);
            /* fall through: keep comparing this pair's other fields */
        } else {
            return ne_fail(ne, a, b, "flag");
        }
    }
    /* `aux` is a CHECKER-written stamp on exactly these two kinds
     * (docs/lang/resolved-ast.md): a CALL's call-kind/method-index
     * classification and an ATTR's field-index/reflection marker. A fresh
     * reify mints `aux = -1` (astvalue.h's own "minted the way derive_node
     * mints" doc) since neither is reproducible from the curated `Call`/
     * `Attr` value alone -- a later type-check of the reified tree restamps
     * it, exactly as it does for any other synthesized declaration. Every
     * OTHER kind's `aux` is a parser-set syntactic fact (a PARAM's
     * vararg/keyword-only marker, for instance) and is compared normally,
     * including inside an Opaque clone. */
    if (a->kind != VELO_AST_CALL && a->kind != VELO_AST_ATTR &&
        a->aux != b->aux) {
        if (node_pair_is_func_type_mut(a, b)) {
            ne_count_declined(ne);
            /* fall through: keep comparing this pair's other fields */
        } else {
            return ne_fail(ne, a, b, "aux");
        }
    }
    /* A FUNC_TYPE's `ival` is its written effect set (`(T) parks -> R`),
     * which `Type` curates no field for either: the same KNOWN GAP as the
     * `mut` positions, as conservative (a slot that loses `parks` refuses
     * a parking value), and tolerated in the same one direction. */
    if (a->kind == VELO_AST_FUNC_TYPE && a->ival != b->ival) {
        if (a->ival != 0 && b->ival == 0 && b->kind == VELO_AST_FUNC_TYPE) {
            ne_count_declined(ne);
        } else {
            return ne_fail(ne, a, b, "effects");
        }
    }
    if (a->doc_len != b->doc_len ||
        (a->doc_len > 0 && memcmp(a->doc, b->doc, a->doc_len) != 0)) {
        return ne_fail(ne, a, b, "doc");
    }
    /* `is_generator`: its own dedicated marker on a TASK_DECL (ast.h),
     * separate from `flag`'s `is_async` -- compared explicitly since it is
     * neither one of the generic slot fields above nor reachable through
     * a/b/c/items. */
    if (a->kind == VELO_AST_TASK_DECL && a->is_generator != b->is_generator) {
        return ne_fail(ne, a, b, "is_generator");
    }
    /* `label`/`label_len` (a FOR/WHILE's `as name` loop label, ast.h) is
     * likewise a dedicated field outside a/b/c/items/kind/text/op/flag/
     * aux/doc, curated as `has_label`/`label` on both structs -- compared
     * explicitly for the same reason `is_generator` is. */
    if ((a->kind == VELO_AST_FOR || a->kind == VELO_AST_WHILE) &&
        (a->label_len != b->label_len ||
         (a->label_len > 0 && memcmp(a->label, b->label, a->label_len) != 0))) {
        return ne_fail(ne, a, b, "label");
    }
    /* `metas`: a TASK_DECL's own `@` decorator attributes (ast.h), likewise
     * outside a/b/c/items -- each element is an ordinary VELO_AST_META node
     * compared as a PAIR; only the LIST ITSELF needs a dedicated arm since
     * `metas` is not reachable through a/b/c/items. */
    if (a->kind == VELO_AST_TASK_DECL && a->metas.count != b->metas.count) {
        return ne_fail(ne, a, b, "metas arity");
    }
    return true;
}

/* Queue @p a / @p b's subtrees, in the order they are compared: the metas,
 * the position, then `a`, `b`, `c` and `items` (pushed in reverse). */
static void
ne_queue_children(ne_t *ne, const velo_ast_node_t *a, const velo_ast_node_t *b)
{
    ne_push(ne, NE_ITEMS, a, b);
    ne_push(ne, a->kind == VELO_AST_TASK_DECL ? NE_TPARAMS : NE_PRES_C, a, b);
    ne_push(ne, NE_PRES_B, a, b);
    ne_push(ne, NE_PRES_A, a, b);
    ne_push(ne, NE_POS, a, b);
    if (a->kind == VELO_AST_TASK_DECL) {
        for (size_t i = a->metas.count; i-- > 0;) {
            ne_push(ne, NE_PAIR, a->metas.items[i], b->metas.items[i]);
        }
    }
}

/* Queue @p a / @p b's items, whose counts already agree. */
static void
ne_queue_items(ne_t *ne, const velo_ast_node_t *a, const velo_ast_node_t *b)
{
    for (size_t i = a->items.count; i-- > 0;) {
        const velo_ast_node_t *ia = a->items.items[i];
        const velo_ast_node_t *ib = b->items.items[i];
        /* A TYPE/FUNC_TYPE/ERRUNION_TYPE's own
         * `items` can hold a bracketed SHAPE LIST (`Tensor[F32, [2, 3]]`'s
         * `[2, 3]`, reflect_type's own doc) -- a bare VELO_AST_LIST node
         * whose role here is "the type's bracket", not an ordinary `ListLit`
         * value. `Type.extents` (ast.velo) reflects only that list's
         * ELEMENTS (each a real `Expr`, correctly position-tracked via the
         * ordinary reify_expr path), never the wrapping list node itself, so
         * reify_type always MINTS a fresh one at the invocation anchor --
         * there is no curated field a real position could have been read
         * off of. `type_bracket_list_ok` skips ONLY that one node's own
         * position (everything else about it -- kind/text/op/flag/aux/
         * arity -- is still checked), then recurses into its ELEMENTS with
         * the AMBIENT `compare_pos` unchanged: an earlier cut of this fix
         * disabled position checking for the whole subtree, silently
         * dropping coverage of the extent expressions' own positions too
         * (they DO round-trip and must stay checked); a later cut hard-
         * coded it back on unconditionally instead, which broke the PRINT
         * leg (whose own `compare_pos = false` must still reach these
         * elements -- a freshly re-parsed printed snippet's line numbering
         * is never the reified tree's). */
        bool ia_is_bracket =
            (a->kind == VELO_AST_TYPE || a->kind == VELO_AST_FUNC_TYPE ||
             a->kind == VELO_AST_ERRUNION_TYPE) &&
            ia != NULL && ib != NULL && ia->kind == VELO_AST_LIST &&
            ib->kind == VELO_AST_LIST;
        ne_push(ne, ia_is_bracket ? NE_BRACKET : NE_PAIR, ia, ib);
    }
}

/* The TYPE-bracket-list exemption the comparison's items step
 * applies: identical to the ordinary comparison except it never compares
 * THIS node's own position (see that call site's comment for why), while
 * its own ELEMENTS still recurse as ordinary pairs
 * with the caller's AMBIENT `compare_pos` unchanged -- an extent
 * expression is a real, correctly round-tripped `Expr` on the primary
 * leg, unlike the bracket list wrapping it, but on the PRINT leg (`compare_
 * pos = false`) it must stay off same as everywhere else in that leg. */
static bool
type_bracket_list_ok(const velo_ast_node_t *a, const velo_ast_node_t *b)
{
    return a->kind == b->kind && a->text_len == b->text_len &&
           (a->text_len == 0 || memcmp(a->text, b->text, a->text_len) == 0) &&
           a->op == b->op && a->flag == b->flag && a->aux == b->aux &&
           a->items.count == b->items.count;
}

/* An `elif`'s else-branch is a BARE IF (`c`), never wrapped in a BLOCK
 * (ast.h's own VELO_AST_IF doc: "c = ... another VELO_AST_IF for `elif`, a
 * VELO_AST_BLOCK for `else`"); the equivalent hand-written `else:\n    if
 * ...:` wraps the SAME shape in a BLOCK. ast.velo's `If` doc treats the two
 * as the same `else_body` on REFLECT (a documented, deliberate conflation:
 * "this loses no distinction the source itself preserves"), and astvalue.c's
 * reify_stmt_impl always reconstructs the BLOCK-wrapped form regardless of
 * which one the ORIGINAL was ("loses no distinction the parser itself
 * preserves any better" -- its own comment). So a genuine `elif` in the
 * ORIGINAL tree is EXPECTED, by this pre-existing S1 design, to reify as
 * `else: <nested if>` rather than round-trip to its own exact bare-IF
 * shape -- `tests/unit/test_lang_astvalue.c`'s own
 * `test_round_trip_stmt_block` already re-parses its expected output the
 * same way rather than comparing against the untouched elif source. This
 * helper generalises that same acceptance to the corpus sweep: unwrap
 * whichever side is the one-statement BLOCK before comparing, so this
 * documented equivalence is never reported as a round-trip bug. */
static void
if_branch_unwrap(const velo_ast_node_t **a, const velo_ast_node_t **b)
{
    if ((*a)->kind == VELO_AST_IF && (*b)->kind == VELO_AST_BLOCK &&
        (*b)->items.count == 1 && (*b)->items.items[0]->kind == VELO_AST_IF) {
        *b = (*b)->items.items[0];
    } else if ((*b)->kind == VELO_AST_IF && (*a)->kind == VELO_AST_BLOCK &&
               (*a)->items.count == 1 &&
               (*a)->items.items[0]->kind == VELO_AST_IF) {
        *a = (*a)->items.items[0];
    }
}

/* One worklist step; false (after ne_fail) on a mismatch. */
static bool
ne_step(ne_t *ne, ne_item_t it)
{
    const velo_ast_node_t *a = it.a;
    const velo_ast_node_t *b = it.b;
    switch (it.step) {
    case NE_IF_BRANCH:
        if_branch_unwrap(&a, &b);
        /* fall through: the unwrapped pair compares as any other */
    case NE_PAIR: {
        if (a == NULL && b == NULL) {
            return true;
        }
        if (a == NULL || b == NULL) {
            return ne_fail(ne, a, b, "one side is NULL");
        }
        bool leaf = false;
        if (!ne_pair_fields(ne, a, b, &leaf)) {
            return false;
        }
        if (!leaf) {
            ne_queue_children(ne, a, b);
        }
        return true;
    }
    case NE_BRACKET:
        if (!type_bracket_list_ok(a, b)) {
            return ne_fail(ne, a, b, "type bracket list");
        }
        ne_queue_items(ne, a, b);
        return true;
    case NE_POS:
        /* `pos`: see node_kind_position_comparable's own doc for which kinds
         * this applies to and why the rest are exempt.
         *
         * `mod_id` is compared via its EFFECTIVE value, not raw, for the
         * same reason astval_reflect_pos (astvalue_reflect.c) reads a node's
         * mod_id that way: the loader stamps `mod_id` on DECLARATIONS only
         * (ast.h's own doc), so `a` -- an ordinary statement/expression in the
         * ORIGINAL tree -- is `0` regardless of which module it is actually in,
         * while `b` -- its REIFIED counterpart -- had reify_apply_pos
         * resolve its `SourcePos.path` back to the REAL module index via
         * astval_mod_id_from_path. `fallback_mod` (the task's own,
         * really-stamped mod_id, threaded down from check_one_task) is
         * astval_reflect_pos's exact fallback, applied here to BOTH sides so
         * the comparison is apples to apples. */
        if (ne->compare_pos && node_kind_position_comparable(a->kind)) {
            uint16_t am = a->mod_id != 0 ? a->mod_id : ne->fallback_mod;
            uint16_t bm = b->mod_id != 0 ? b->mod_id : ne->fallback_mod;
            if (a->line != b->line || a->col != b->col || am != bm) {
                return ne_fail(ne, a, b, "position");
            }
        }
        return true;
    case NE_PRES_A:
        if ((a->a == NULL) != (b->a == NULL)) {
            return ne_fail(ne, a, b, "a-child presence");
        }
        if (a->a != NULL) {
            ne_push(ne, NE_PAIR, a->a, b->a);
        }
        return true;
    case NE_PRES_B:
        if ((a->b == NULL) != (b->b == NULL)) {
            return ne_fail(ne, a, b, "b-child presence");
        }
        if (a->b != NULL) {
            ne_push(ne, NE_PAIR, a->b, b->b);
        }
        return true;
    case NE_PRES_C:
        if ((a->c == NULL) != (b->c == NULL)) {
            return ne_fail(ne, a, b, "c-child presence");
        }
        /* An IF's `c` (else branch) needs the elif/else-block equivalence;
         * every other kind's `c` compares plainly. */
        if (a->c != NULL) {
            ne_push(ne, a->kind == VELO_AST_IF ? NE_IF_BRANCH : NE_PAIR, a->c,
                    b->c);
        }
        return true;
    case NE_TPARAMS: {
        /* `TaskDecl.type_params` is a name list: a reified name carries no
         * position of its own, so the names are compared, not the nodes. */
        size_t na = a->c != NULL ? a->c->items.count : 0;
        size_t nb = b->c != NULL ? b->c->items.count : 0;
        if (na != nb) {
            return ne_fail(ne, a, b, "type parameter arity");
        }
        for (size_t i = 0; i < na; i++) {
            const velo_ast_node_t *ta = a->c->items.items[i];
            const velo_ast_node_t *tb = b->c->items.items[i];
            if (ta->text_len != tb->text_len ||
                memcmp(ta->text, tb->text, ta->text_len) != 0 ||
                (ta->a == NULL) != (tb->a == NULL)) {
                return ne_fail(ne, ta, tb, "type parameter");
            }
        }
        return true;
    }
    case NE_ITEMS:
        if (a->items.count != b->items.count) {
            return ne_fail(ne, a, b, "list arity");
        }
        ne_queue_items(ne, a, b);
        return true;
    }
    return true;
}

/* @param declined  Incremented once for every node-local tolerance applied
 *        (the two predicates above) -- NULL to not count. A non-zero count
 *        on an overall `true` return means the trees matched only because
 *        of a known, documented gap somewhere inside them; the caller
 *        (check_one_task) still reports that as `ok` (a genuine structural
 *        match, up to the documented exception), additionally tallying the
 *        count into `report->tolerated` for visibility -- never `declined`,
 *        which is reserved for the separate case of no tree to compare at
 *        all (a reify refusal, or a decorated task declined before reflect
 *        even runs).
 * @param bare_extent_declined  Incremented ONLY for the bare-Array-extent
 *        tolerance (`node_pair_is_bare_array_extent`), never for the
 *        f-string one -- a SEPARATE tally from `declined` because the two
 *        tolerances are not interchangeable
 *        for the PRINT leg's own gating: an f-string-only tolerance here
 *        means neither side of the reified-vs-reprinted compare carries the
 *        provenance marker either, so that leg needs no tolerance of its
 *        own and is safe to attempt; a bare-extent tolerance means the
 *        REIFIED tree already carries the wrong (`TYPE`) kind at that
 *        position, which the printer re-spells as plain digits that
 *        RE-PARSE back to `INT` -- the reverse-direction kind mismatch
 *        `node_pair_is_bare_array_extent` does not recognise (it is written
 *        for original-INT-vs-reified-TYPE, not reified-TYPE-vs-reprinted-
 *        INT), so the print leg must be skipped outright rather than fail a
 *        real PRINT-MISMATCH over a gap this sweep already knows about.
 *        NULL to not count (`check_print_leg`'s own inner compare, which is
 *        pre-gated on this count already being zero at the call site). */
static bool
velo_ast_nodes_equal(const velo_ast_node_t *a, const velo_ast_node_t *b,
                     const velo_ast_node_t **mismatch_a,
                     const velo_ast_node_t **mismatch_b, const char **reason,
                     size_t *declined, size_t *bare_extent_declined,
                     bool compare_pos, uint16_t fallback_mod)
{
    ne_t ne = {.mismatch_a = mismatch_a,
               .mismatch_b = mismatch_b,
               .reason = reason,
               .declined = declined,
               .bare_extent_declined = bare_extent_declined,
               .compare_pos = compare_pos,
               .fallback_mod = fallback_mod};
    bool ok = true;
    ne_push(&ne, NE_PAIR, a, b);
    while (ok && ne.n > 0 && !ne.oom) {
        ok = ne_step(&ne, ne.v[--ne.n]);
    }
    if (ok && ne.oom) {
        ok = ne_fail(&ne, a, b, "out of memory");
    }
    free(ne.v);
    return ok;
}

/* True iff `text` (length `len`) contains the reserved "___" triple
 * underscore the lexer refuses in ordinary source (parser.c: "contains
 * '___', which the compiler reserves for the names it mints"). */
static bool
text_has_mangle_marker(const char *text, uint32_t len)
{
    if (text == NULL || len < 3) {
        return false;
    }
    for (uint32_t i = 0; i + 3 <= len; i++) {
        if (text[i] == '_' && text[i + 1] == '_' && text[i + 2] == '_') {
            return true;
        }
    }
    return false;
}

/* True iff `node` (or anything under it) carries a MANGLED, monomorphized
 * name -- a generic call's callee rewritten to `max___G___int` by a
 * successful check (mangle.h). The PRINT leg
 * must skip such a task entirely: the mangled text is a byte-for-byte
 * faithful part of the CHECKED tree this sweep reflects (so the primary
 * round-trip's structural compare is unaffected), but it is not valid
 * SOURCE text -- the lexer itself refuses any identifier containing "___"
 * outside the mangler's own output, so printing it and re-parsing the
 * result cannot ever succeed. Walks the same a/b/c/items shape
 * `velo_ast_nodes_equal` does. */
static velo_ast_visit_t
subtree_has_mangled_name_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    if (text_has_mangle_marker(node->text, node->text_len)) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subtree_has_mangled_name(const velo_ast_node_t *node)
{
    return velo_ast_visit(node, subtree_has_mangled_name_visit, NULL);
}

/* True iff `node` (or anything under it) contains a BARE VELO_AST_BLOCK
 * sitting as a plain STATEMENT -- a member of some `items` list -- rather
 * than as an IF/WHILE/FOR/DEFER/TASK_DECL's own `b`/`c` body child.
 * `with <resource> as <name>:` (a
 * File context manager) desugars AT PARSE TIME (parser.c's
 * parse_with_file) into exactly this shape: one synthesized BLOCK -- `{
 * <name> = <resource>; defer: close(<name>); <body spliced> }` -- spliced
 * into the ENCLOSING statement list as a single item, not flattened into
 * it. `ast.velo`'s `Block` curates `body: List[Stmt]`, and its printer's
 * `Block` arm (`stmt_to_source`) prints that list's statements INLINE,
 * with no delimiter of its own -- correct for a BLOCK used as the task's
 * (or an if/while/for's) own body, which is exactly how `block_to_source`
 * is actually invoked everywhere else, but wrong for a BLOCK nested as an
 * ORDINARY STATEMENT: there is no surface syntax for a bare, free-standing
 * block, so re-parsing the printed lines merges them into the ENCLOSING
 * list, changing that list's own arity -- a real printer limitation, not
 * a reflect/reify bug (the reified TREE still carries the nested BLOCK
 * faithfully; only PRINTING it loses the nesting). Walks the same
 * a/b/c/items shape `velo_ast_nodes_equal`/`subtree_has_mangled_name` do;
 * unlike that one, each `items` entry is checked for its OWN kind before
 * recursing into it (a BLOCK reached as `b`/`c` is fine and must not
 * trip this, which is why the check is scoped to `items` members only). */
static velo_ast_visit_t
naked_block_visit(const velo_ast_node_t *node, void *ctx)
{
    (void)ctx;
    for (size_t i = 0; i < node->items.count; i++) {
        const velo_ast_node_t *item = node->items.items[i];
        if (item != NULL && item->kind == VELO_AST_BLOCK) {
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subtree_has_naked_block_stmt(const velo_ast_node_t *node)
{
    return velo_ast_visit(node, naked_block_visit, NULL);
}

/* ---- Opaque census --------------------------------------------------------
 */

static void
census_hook(void *user, velo_ast_kind_t kind)
{
    velo_ast_roundtrip_report_t *report = (velo_ast_roundtrip_report_t *)user;
    for (size_t i = 0; i < report->census_count; i++) {
        if (report->census[i].ast_kind == kind) {
            report->census[i].count++;
            return;
        }
    }
    if (report->census_count == report->census_cap) {
        size_t ncap = report->census_cap == 0 ? 16 : report->census_cap * 2;
        velo_ast_roundtrip_census_entry_t *grown =
            (velo_ast_roundtrip_census_entry_t *)realloc(report->census,
                                                         ncap * sizeof(*grown));
        if (grown == NULL) {
            return; /* best-effort: drop the tally rather than crash */
        }
        report->census = grown;
        report->census_cap = ncap;
    }
    report->census[report->census_count].ast_kind = kind;
    report->census[report->census_count].count = 1;
    report->census_count++;
}

/* THE CENSUS AS A VELO PASS (docs/lang/passes.md): the census
 * the hook above tallies during reflect, computed instead by
 * `opaque_census_collect` — src/velo/lang/passes/opaque_census.velo,
 * compiled with `--emit-lib` and checked in beside it — over the TaskDecl
 * @p taskdecl the primary reflect just produced. The value crosses into the
 * pass's C mirror through the export bridge (velo_exportvalue_to_mirror over
 * the pass's own shape table); the pass returns every Opaque HANDLE in the
 * tree, and each is classified HERE by the kind of the node @p ctx registered
 * under it. That split is the only one available: an Opaque's original kind
 * is outside the curated surface by definition, so no velo code can name it.
 * A handle registered for an EMPTY slot (reflect_expr(NULL) — the node is
 * NULL) is no census entry, which is exactly the hook's own `node != NULL`
 * rule. False (with @p why set) on a refusal, a fault, or a handle the reflect
 * never issued — each a defect in the pass or the bridge, never a census. */
static bool
census_by_pass(const velo_astvalue_ctx_t *ctx,
               const velo_astvalue_decls_t *decls, velo_lang_cell_t taskdecl,
               velo_ast_roundtrip_report_t *report, char *why, size_t whylen)
{
    velo_export_arena_t *arena = velo_export_arena_create();
    if (arena == NULL) {
        snprintf(why, whylen, "no arena (allocation failure)");
        return false;
    }
    velo_exportvalue_ctx_t ev;
    velo_exportvalue_ctx_init(&ev, decls->decl, VELO_ASTVAL_COUNT, NULL, NULL,
                              NULL, NULL);
    bool ok = false;
    void *mirror = NULL;
    if (!velo_exportvalue_to_mirror(&ev, &opaque_census_shape_ast_TaskDecl,
                                    taskdecl, arena, &mirror)) {
        snprintf(why, whylen, "bridge: %s",
                 ev.err[0] != '\0' ? ev.err : "(allocation failure)");
        goto out;
    }
    velo_export_err_t err;
    struct opaque_census_List_int handles = opaque_census_collect(
        arena, (const struct opaque_census_ast_TaskDecl *)mirror, &err);
    if (err.code != VELO_SUCCESS) {
        snprintf(why, whylen,
                 "opaque_census_collect faulted (code %d at %s:%u)",
                 (int)err.code, err.path != NULL ? err.path : "?", err.line);
        goto out;
    }
    for (int64_t i = 0; i < handles.len; i++) {
        int64_t h = handles.items[i];
        if (h < 0 || (uint64_t)h >= (uint64_t)ctx->opaque_count) {
            snprintf(why, whylen,
                     "opaque_census_collect returned handle %lld, which the "
                     "reflect never issued (%zu were)",
                     (long long)h, ctx->opaque_count);
            goto out;
        }
        const velo_ast_node_t *node = ctx->opaque_nodes[h];
        if (node != NULL) {
            census_hook(report, node->kind);
        }
    }
    ok = true;
out:
    velo_exportvalue_ctx_fini(&ev);
    velo_export_arena_destroy(arena);
    return ok;
}

void
velo_ast_roundtrip_report_destroy(velo_ast_roundtrip_report_t *report)
{
    if (report == NULL) {
        return;
    }
    free(report->census);
    memset(report, 0, sizeof(*report));
}

/* ---- the round-trip check itself ------------------------------------------
 */

/* The PRINT leg: `task_to_source(taskdecl_val, 0, "task")`,
 * run on `printer_program` via the same `velo_lang_macro_run` mechanism a
 * `@macro` task's procedural body runs on (typecheck_macro.c's own call is
 * the template this mirrors), re-parsed, and compared against
 * `reified_task` -- the shape `task_to_source` itself produces (e.g. an
 * `elif` prints as an explicit `else:`), so this is the apples-to-apples
 * side, not `task` (see ast_roundtrip.h's own doc on this parameter).
 * `strpool` is the caller's (check_one_task's) own -- borrowed only to mint
 * the "task" keyword argument, never touched after this returns. */
static void
check_print_leg(const velo_ast_node_t *task, velo_lang_cell_t taskdecl_val,
                const velo_ast_node_t *reified_task,
                const struct velo_lang_program *printer_program,
                struct velo_lang_string_pool *strpool, FILE *diag_out,
                velo_ast_roundtrip_report_t *report)
{
    struct velo_lang_string *kw = velo_lang_string_new(strpool, "task", 4);
    if (kw == NULL) {
        report->print_error++;
        return;
    }
    velo_lang_cell_t args[3];
    args[0] = taskdecl_val;
    args[1] = velo_lang_cell_make(VELO_LANG_INT, velo_lang_int(0));
    args[2] = velo_lang_cell_make(VELO_LANG_STRING, velo_lang_string_value(kw));

    velo_lang_macro_run_t *run = NULL;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc =
        velo_lang_macro_run(printer_program, "task_to_source", args, 3,
                            (int64_t)VELO_CONFIG_MACRO_FUEL, &run, &diag);
    if (rc != VELO_SUCCESS) {
        report->print_error++;
        if (diag_out != NULL) {
            fprintf(diag_out,
                    "ast-roundtrip: PRINT-ERROR: '%.*s' (line %u): "
                    "task_to_source failed: %s\n",
                    (int)task->text_len, task->text, task->line, diag.msg);
        }
        return;
    }
    /* `task_to_source -> str`: the result is the bare string by its static
     * kind, never by the cell's tag */
    struct velo_lang_string *rstr =
        velo_lang_macro_run_result_kind(run) == VELO_LT_STRING
            ? velo_lang_cell_payload(velo_lang_macro_run_result(run)).as.str
            : NULL;
    if (rstr == NULL) {
        report->print_error++;
        velo_lang_macro_run_free(run);
        return;
    }
    /* Copy the bytes out (prefixed with a throwaway module docstring, which
     * a bare fragment needs to parse as a PROGRAM, and followed by an
     * `import time`, so a printed `time.sleep(d)` lowers to the park as the
     * reified one is) BEFORE freeing `run` -- `result` borrows its pools
     * (vm.h's own contract). */
    static const char k_prefix[] = "\"\"\"m\"\"\"\n";
    static const char k_suffix[] = "\nimport time\n";
    size_t body = velo_lang_str_len(rstr);
    size_t total = (sizeof(k_prefix) - 1) + body + (sizeof(k_suffix) - 1);
    char *src = (char *)malloc(total + 1);
    if (src == NULL) {
        report->print_error++;
        velo_lang_macro_run_free(run);
        return;
    }
    memcpy(src, k_prefix, sizeof(k_prefix) - 1);
    memcpy(src + (sizeof(k_prefix) - 1), velo_lang_str_bytes(rstr), body);
    memcpy(src + (sizeof(k_prefix) - 1) + body, k_suffix, sizeof(k_suffix) - 1);
    src[total] = '\0';
    velo_lang_macro_run_free(run);

    velo_token_list_t toks = {0};
    velo_ast_node_t *reprog = NULL;
    bool parse_ok = velo_lexer_run(src, total, &toks) == VELO_SUCCESS &&
                    velo_parse(&toks, &reprog, NULL) == VELO_SUCCESS &&
                    reprog != NULL && reprog->items.count == 2 &&
                    reprog->items.items[0]->kind == VELO_AST_TASK_DECL;
    if (!parse_ok) {
        report->print_error++;
        if (diag_out != NULL) {
            fprintf(diag_out,
                    "ast-roundtrip: PRINT-ERROR: '%.*s' (line %u): printed "
                    "source did not re-parse as one TASK_DECL\n",
                    (int)task->text_len, task->text, task->line);
            if (getenv("VELO_AST_RT_DUMP") != NULL) {
                fprintf(diag_out, "--- printed source ---\n%s\n---\n", src);
            }
        }
    } else {
        const velo_ast_node_t *mismatch_a = NULL;
        const velo_ast_node_t *mismatch_b = NULL;
        const char *why = NULL;
        /* A real counter, not NULL (review follow-up): the
         * SAME node-local f-string-provenance gap the primary leg tolerates
         * can, in principle, recur here too (a printed f-string desugars to
         * the identical STRING/BINARY-with-`+` shape, which still carries no
         * curated `flag`) -- tolerating it here rather than failing the
         * whole print leg over it. In practice the two sides being compared
         * here (the REIFIED tree and the re-parsed PRINTED text) both
         * already lack the true-provenance `flag` a fresh mint never sets,
         * so this rarely fires; it exists so a print-leg-local occurrence is
         * tolerated-and-counted rather than reported as a false
         * PRINT-MISMATCH. */
        size_t print_declines = 0;
        /* compare_pos = false: the REIFIED tree's positions
         * are real source coordinates, but the RE-PARSED side's are a
         * freshly re-lexed printed SNIPPET's own synthetic line/col,
         * starting over at its own line 1 -- the two were never the same
         * coordinate system, so comparing them here would fail on every
         * task in the corpus for a "mismatch" that says nothing about
         * reify. */
        if (velo_ast_nodes_equal(reified_task, reprog->items.items[0],
                                 &mismatch_a, &mismatch_b, &why,
                                 &print_declines, NULL, false, 0)) {
            report->print_ok++;
            report->tolerated += print_declines;
        } else {
            report->print_mismatch++;
            if (diag_out != NULL) {
                fprintf(
                    diag_out,
                    "ast-roundtrip: PRINT-MISMATCH: '%.*s' (line %u): "
                    "differs at %s (reified %s@%u vs re-parsed %s@%u)\n",
                    (int)task->text_len, task->text, task->line,
                    why != NULL ? why : "(unknown)",
                    mismatch_a != NULL ? velo_ast_kind_name(mismatch_a->kind)
                                       : "?",
                    mismatch_a != NULL ? mismatch_a->line : 0,
                    mismatch_b != NULL ? velo_ast_kind_name(mismatch_b->kind)
                                       : "?",
                    mismatch_b != NULL ? mismatch_b->line : 0);
                if (getenv("VELO_AST_RT_DUMP") != NULL) {
                    fprintf(diag_out, "--- printed source ---\n%s\n---\n", src);
                }
            }
        }
    }
    if (reprog != NULL) {
        velo_ast_free(reprog);
    }
    velo_token_list_destroy(&toks);
    free(src);
}

/* THE BRIDGE LEG (docs/export-structured-design.md §4 step
 * 4): `task` -> reflect -> the library's C MIRROR (through its generated
 * `TaskDecl` shape table, velo_astexport_reflect_taskdecl) -> VM value ->
 * reify (velo_astexport_reify_taskdecl), compared against @p primary, the
 * tree the PRIMARY leg reified straight from reflect. Both are reified from
 * VM values that must be identical if the shape table and the generic
 * converter (exportvalue.c) are right — a swapped offset, a wrong kind, a
 * dropped list element or a mis-numbered sum tag shows as a MISMATCH naming
 * the node, never as a passing sweep. Shares @p ctx with the primary leg on
 * purpose: an Opaque handle the bridged reflect registers resolves through
 * the same registry on the way back. */
static void
check_bridge_leg(const velo_ast_node_t *program, const velo_ast_node_t *task,
                 const velo_ast_node_t *primary,
                 const velo_astvalue_decls_t *decls, velo_astvalue_ctx_t *ctx,
                 const velo_ast_roundtrip_bridge_t *bridge, FILE *diag_out,
                 velo_ast_roundtrip_report_t *report)
{
    velo_export_arena_t *arena = velo_export_arena_create();
    void *mirror = NULL;
    velo_ast_node_t *back = NULL;
    const char *stage = "reflect into the mirror";
    /* The census hook is the PRIMARY leg's (review finding, S3): this leg
     * reflects the same task a second time, and every Opaque it meets would
     * be tallied twice. Silenced around the bridged reflect, restored after
     * — the registry itself is shared on purpose (the Opaque handles). */
    void (*census)(void *, velo_ast_kind_t) = ctx->opaque_census;
    void *census_user = ctx->opaque_census_user;
    ctx->opaque_census = NULL;
    ctx->opaque_census_user = NULL;
    bool reflected =
        arena != NULL &&
        velo_astexport_reflect_taskdecl(ctx, decls, task, arena,
                                        bridge->taskdecl_shape, &mirror) &&
        mirror != NULL;
    ctx->opaque_census = census;
    ctx->opaque_census_user = census_user;
    if (reflected) {
        stage = "reify from the mirror";
        back = velo_astexport_reify_taskdecl(
            ctx, decls, (velo_ast_node_t *)program, bridge->taskdecl_shape,
            mirror, task);
    }
    if (back == NULL) {
        report->bridge_error++;
        if (diag_out != NULL) {
            fprintf(diag_out,
                    "ast-roundtrip: BRIDGE ERROR: '%.*s' (line %u): %s "
                    "failed: %s\n",
                    (int)task->text_len, task->text, task->line, stage,
                    arena == NULL ? "(no arena: allocation failure)"
                    : ctx->reify_err[0] != '\0' ? ctx->reify_err
                                                : "(no detail)");
        }
        velo_export_arena_destroy(arena);
        return;
    }
    const velo_ast_node_t *mismatch_a = NULL;
    const velo_ast_node_t *mismatch_b = NULL;
    const char *why = NULL;
    size_t declines = 0;
    size_t bare_extent_declines = 0;
    /* Two REIFIED trees: no original-vs-reified tolerance can apply (the
     * f-string / bare-extent predicates key on an original node's own
     * marks, which a fresh mint never carries), and POSITIONS are compared —
     * both legs mint at the same anchor, and an Opaque clone on either side
     * keeps its original's position, so even those must agree. */
    if (velo_ast_nodes_equal(primary, back, &mismatch_a, &mismatch_b, &why,
                             &declines, &bare_extent_declines, true,
                             task->mod_id)) {
        report->bridge_ok++;
    } else {
        report->bridge_mismatch++;
        if (diag_out != NULL) {
            fprintf(
                diag_out,
                "ast-roundtrip: BRIDGE MISMATCH: '%.*s' (line %u): the "
                "bridged tree differs at %s (direct %s@%u vs bridged "
                "%s@%u)\n",
                (int)task->text_len, task->text, task->line,
                why != NULL ? why : "(unknown)",
                mismatch_a != NULL ? velo_ast_kind_name(mismatch_a->kind) : "?",
                mismatch_a != NULL ? mismatch_a->line : 0,
                mismatch_b != NULL ? velo_ast_kind_name(mismatch_b->kind) : "?",
                mismatch_b != NULL ? mismatch_b->line : 0);
        }
    }
    velo_ast_free(back);
    velo_export_arena_destroy(arena);
}

/* Does generic task @p task give a type parameter an annotation? */
static bool
task_has_annotated_tparam(const velo_ast_node_t *task)
{
    if (!velo_ast_decl_is_generic(task)) {
        return false;
    }
    for (size_t i = 0; i < task->c->items.count; i++) {
        if (task->c->items.items[i]->a != NULL) {
            return true;
        }
    }
    return false;
}

/* Round-trips one TASK_DECL. Tallies its outcome into `report` and prints a
 * diagnostic line for MISMATCH/ERROR to `diag_out` (if non-NULL). */
static void
check_one_task(const velo_ast_node_t *program, const velo_ast_node_t *task,
               const velo_astvalue_decls_t *decls, FILE *diag_out,
               const struct velo_lang_program *printer_program,
               const velo_ast_roundtrip_bridge_t *bridge,
               velo_ast_roundtrip_census_impl_t census_impl,
               velo_ast_roundtrip_report_t *report)
{
    /* Any depth: reflect keeps a subtree past its depth bound as one Opaque
     * handle, and the structural compare walks with an explicit worklist. */
    /* A decorated task gets a REAL comparison, not a decline: `TaskDecl`
     * would otherwise drop every `@` decorator silently and still report
     * the task `ok` -- the false "nothing missing" reading this sweep
     * exists to catch. `TaskDecl.metas` (ast.velo) is curated, and
     * `velo_ast_nodes_equal`'s TASK_DECL arm
     * compares `metas` structurally, the same way it already compares
     * `is_generator`/`label`. */

    velo_astvalue_ctx_t ctx;
    velo_astvalue_ctx_init(&ctx);
    /* The C original tallies during reflect; the velo pass tallies after it
     * (census_by_pass), so the hook stays unset for it. */
    if (census_impl == VELO_AST_ROUNDTRIP_CENSUS_C) {
        ctx.opaque_census = census_hook;
        ctx.opaque_census_user = report;
        report->census_tasks_by_hook++;
    }
    ctx.owner_program = program;
    /* `task` is itself a DECL, so its own `mod_id` IS really stamped (ast.h:
     * the loader stamps declarations, not every node) -- the fallback
     * astval_reflect_pos needs for every statement/expression reached while
     * walking `task`'s own body, none of which carries its own. */
    ctx.cur_mod = task->mod_id;

    velo_lang_struct_pool_t spool = {0};
    velo_lang_list_pool_t lpool = {0};
    velo_lang_string_pool_t strpool = {0};

    velo_lang_cell_t taskdecl_val;
    if (!velo_astvalue_reflect_taskdecl(&ctx, decls, &spool, &lpool, &strpool,
                                        task, &taskdecl_val)) {
        report->error++;
        if (diag_out != NULL) {
            fprintf(diag_out,
                    "ast-roundtrip: ERROR: '%.*s' (line %u): reflect_taskdecl "
                    "failed (allocation failure)\n",
                    (int)task->text_len, task->text, task->line);
        }
        goto done;
    }

    if (census_impl == VELO_AST_ROUNDTRIP_CENSUS_VELO) {
        char why[VELO_LANG_EVAL_ERROR_MAX + 64];
        if (!census_by_pass(&ctx, decls, taskdecl_val, report, why,
                            sizeof why)) {
            report->error++;
            if (diag_out != NULL) {
                fprintf(diag_out,
                        "ast-roundtrip: ERROR: '%.*s' (line %u): the velo "
                        "census pass failed: %s\n",
                        (int)task->text_len, task->text, task->line, why);
            }
            goto done;
        }
        report->census_tasks_by_pass++;
    }

    struct velo_lang_list *one =
        velo_lang_list_new(&lpool, 0, VELO_LT_STRUCT); /* List[TaskDecl] */
    /* reflect_taskdecl's value is the TaskDecl struct (its macro-ABI cell,
     * widened from the bare kind): its payload is the element */
    if (one == NULL ||
        !velo_lang_list_append(one, velo_lang_cell_payload(taskdecl_val))) {
        report->error++;
        if (diag_out != NULL) {
            fprintf(diag_out,
                    "ast-roundtrip: ERROR: '%.*s' (line %u): could not build "
                    "the singleton List[TaskDecl] (allocation failure)\n",
                    (int)task->text_len, task->text, task->line);
        }
        goto done;
    }
    velo_ast_list_t reified = {0};
    bool reify_ok = velo_astvalue_reify_decl_list(
        &ctx, decls, (velo_ast_node_t *)program, one, task, &reified);
    if (!reify_ok) {
        /* A has_default/is_vararg parameter is a KNOWN, documented reify
         * boundary (astvalue.h's TaskDecl/Param doc) -- not a bug. Every
         * other refusal (a malformed doc that should be impossible for a
         * node reflected from real source, an unresolvable Opaque, OOM) is
         * unrecognised and worth a look. */
        bool known = strstr(ctx.reify_err, "has_default=True") != NULL ||
                     strstr(ctx.reify_err, "is_vararg=True") != NULL;
        if (known) {
            report->declined++;
        } else {
            report->error++;
            if (diag_out != NULL) {
                fprintf(diag_out,
                        "ast-roundtrip: ERROR: '%.*s' (line %u): "
                        "reify_decl_list failed: %s\n",
                        (int)task->text_len, task->text, task->line,
                        ctx.reify_err[0] != '\0' ? ctx.reify_err
                                                 : "(no detail)");
            }
        }
        for (size_t i = 0; i < reified.count; i++) {
            velo_ast_free(reified.items[i]);
        }
        free((void *)reified.items);
        goto done;
    }

    if (task_has_annotated_tparam(task)) {
        /* `TaskDecl.type_params` (ast.velo) carries names only, so a bound
         * or a value parameter (`[T: P]`, `[N: int]`) reifies without its
         * annotation: no faithful tree to compare. */
        report->declined++;
        for (size_t i = 0; i < reified.count; i++) {
            velo_ast_free(reified.items[i]);
        }
        free((void *)reified.items);
        goto done;
    }

    if (reified.count != 1) {
        report->error++;
        if (diag_out != NULL) {
            fprintf(diag_out,
                    "ast-roundtrip: ERROR: '%.*s' (line %u): reify_decl_list "
                    "produced %zu declarations, expected 1\n",
                    (int)task->text_len, task->text, task->line, reified.count);
        }
        for (size_t i = 0; i < reified.count; i++) {
            velo_ast_free(reified.items[i]);
        }
        free((void *)reified.items);
        goto done;
    }

    const velo_ast_node_t *mismatch_a = NULL;
    const velo_ast_node_t *mismatch_b = NULL;
    const char *why = NULL;
    size_t node_declines = 0;
    size_t bare_extent_declines = 0;
    if (velo_ast_nodes_equal(task, reified.items[0], &mismatch_a, &mismatch_b,
                             &why, &node_declines, &bare_extent_declines, true,
                             task->mod_id)) {
        report->ok++;
        /* `node_declines` tallies a node-local KNOWN, documented gap
         * tolerated along the way (node_pair_is_fstring_provenance /
         * node_pair_is_bare_array_extent's own docs) -- the trees are
         * genuinely equal UP TO that documented exception, so this counts
         * as `ok`, not `declined` (`declined` stays the has_default/
         * is_vararg REIFY REFUSAL below, a different code path entirely:
         * reify never even produces a tree to compare there). Tallied into
         * `report->tolerated` purely for visibility -- never silently
         * invisible, never inflating a `mismatch`/`declined` count that
         * would suggest a problem this is not. */
        report->tolerated += node_declines;
        if (bridge != NULL) {
            /* The BRIDGE leg, only off a primary `ok`: a
             * tree the direct round trip already mangles would make every
             * bridge compare a second report of the same defect. It owns
             * its own arena and (inside the wrappers) its own pools; what it
             * SHARES with this leg is the ctx — the Opaque registry on
             * purpose, and the census hook, which it silences while it
             * reflects (see check_bridge_leg). */
            check_bridge_leg(program, task, reified.items[0], decls, &ctx,
                             bridge, diag_out, report);
        }
        /* The PRINT leg: only when the caller supplied a
         * printer, and only for a task the printer can round-trip AT ALL:
         * no Opaque anywhere (it prints as a fixed, unfaithful placeholder
         * -- see ast.velo's own printer-section doc -- so re-parsing it
         * would report a KNOWN difference, not a found one), no NAKED
         * BLOCK STATEMENT anywhere (`subtree_has_naked_
         * block_stmt`'s own doc: the `with <file> as <name>:` desugar's
         * synthesized BLOCK has no surface syntax to print back to, found
         * once curating `Defer` stopped that shape from being Opaque-
         * skipped by construction), a BODY
         * (a body-less @extern/@native task -- has_body=False -- prints
         * `pass` for its empty `body: List[Stmt]`, since nothing curates
         * the decorator that would make an empty body legal on its own;
         * re-parsing that `pass` mints a REAL body where the reified tree
         * has none, which is the printer's documented limitation, not a
         * reflect/reify bug), no MANGLED, monomorphized name (a generic
         * call's callee rewritten to `max___G___int` by a successful check
         * -- faithful text the lexer itself refuses to re-read, see
         * subtree_has_mangled_name's own doc), and no BARE-ARRAY-EXTENT
         * tolerance (`bare_extent_declines == 0`): that one tolerance, UNLIKE
         * the f-string one, genuinely poisons this leg too -- the REIFIED
         * tree already carries the wrong `TYPE` kind at that position (the
         * gap `node_pair_is_bare_array_extent` tolerates), which the
         * printer re-spells as plain digits that RE-PARSE back to `INT`, a
         * reverse-direction kind mismatch that predicate was never written
         * to recognise, so printing would report a confident but false
         * PRINT-MISMATCH over a gap this sweep already knows about (MEASURED:
         * removing the `node_declines == 0` gate below it made three examples'
         * bare-Array-extent cases fail here). An
         * f-string-only tolerance (`node_declines > bare_extent_declines`)
         * does NOT gate the print leg: it tallies a tolerance on the
         * PRIMARY leg's compare (`task` vs the reified tree), which says
         * nothing about whether THIS leg's own compare (the reified tree
         * vs the re-parsed printed text -- both already past the primary
         * leg's tolerance, and both already lacking the true-provenance
         * `flag` a fresh mint never sets) needs one; `check_print_leg`
         * carries its own tolerance into its own compare regardless. */
        if (printer_program != NULL && ctx.opaque_count == 0 &&
            task->b != NULL && bare_extent_declines == 0 &&
            !subtree_has_mangled_name(task) &&
            !subtree_has_naked_block_stmt(task)) {
            check_print_leg(task, taskdecl_val, reified.items[0],
                            printer_program, &strpool, diag_out, report);
        } else if (printer_program != NULL) {
            report->print_skipped++;
        }
    } else {
        if (getenv("VELO_AST_RT_DUMP") != NULL) {
            velo_text_printf(stderr, "=== ORIGINAL %.*s ===\n",
                             (int)task->text_len, task->text);
            velo_ast_dump(task, stderr);
            velo_text_printf(stderr, "=== REIFIED %.*s ===\n",
                             (int)task->text_len, task->text);
            velo_ast_dump(reified.items[0], stderr);
        }
        report->mismatch++;
        if (diag_out != NULL) {
            fprintf(
                diag_out,
                "ast-roundtrip: MISMATCH: '%.*s' (line %u): differs at "
                "%s (original %s@%u vs reified %s@%u)\n",
                (int)task->text_len, task->text, task->line,
                why != NULL ? why : "(unknown)",
                mismatch_a != NULL ? velo_ast_kind_name(mismatch_a->kind) : "?",
                mismatch_a != NULL ? mismatch_a->line : 0,
                mismatch_b != NULL ? velo_ast_kind_name(mismatch_b->kind) : "?",
                mismatch_b != NULL ? mismatch_b->line : 0);
        }
    }
    velo_ast_free(reified.items[0]);
    free((void *)reified.items);

done:
    velo_lang_struct_pool_free(&spool);
    velo_lang_list_pool_free(&lpool);
    velo_lang_string_pool_free(&strpool);
    velo_astvalue_ctx_fini(&ctx);
}

/* Walks `decl`'s method container (STRUCT_DECL/ENUM_DECL's `b`, NULL for
 * none) and checks every method TASK_DECL. */
static void
check_methods(const velo_ast_node_t *program, const velo_ast_node_t *decl,
              const velo_astvalue_decls_t *decls, FILE *diag_out,
              const struct velo_lang_program *printer_program,
              const velo_ast_roundtrip_bridge_t *bridge,
              velo_ast_roundtrip_census_impl_t census_impl,
              velo_ast_roundtrip_report_t *report)
{
    if (decl->b == NULL) {
        return;
    }
    for (size_t i = 0; i < decl->b->items.count; i++) {
        const velo_ast_node_t *m = decl->b->items.items[i];
        if (m->kind != VELO_AST_TASK_DECL || m->mono_clone || m->derived) {
            continue;
        }
        check_one_task(program, m, decls, diag_out, printer_program, bridge,
                       census_impl, report);
    }
}

/* Every count a false return reports on: the three legs' mismatches and
 * errors. */
static size_t
report_failures(const velo_ast_roundtrip_report_t *report)
{
    return report->mismatch + report->error + report->print_mismatch +
           report->print_error + report->bridge_mismatch + report->bridge_error;
}

bool
velo_ast_roundtrip_check_program(
    const velo_ast_node_t *program, const velo_astvalue_decls_t *decls,
    FILE *diag_out, const struct velo_lang_program *printer_program,
    const velo_ast_roundtrip_bridge_t *bridge,
    velo_ast_roundtrip_census_impl_t census_impl,
    velo_ast_roundtrip_report_t *report)
{
    if (program == NULL) {
        return true;
    }
    size_t before = report_failures(report);
    /* The pass's library context: idempotent, one per call (the exports
     * refuse to run without it, and fini below leaves nothing behind for a
     * leak checker). An init failure is every task's error. */
    if (census_impl == VELO_AST_ROUNDTRIP_CENSUS_VELO &&
        !opaque_census_init()) {
        report->error++;
        if (diag_out != NULL) {
            fprintf(diag_out, "ast-roundtrip: ERROR: the velo census pass's "
                              "library context could not be created\n");
        }
        return false;
    }
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *item = program->items.items[i];
        switch (item->kind) {
        case VELO_AST_TASK_DECL:
            if (!item->mono_clone && !item->derived) {
                check_one_task(program, item, decls, diag_out, printer_program,
                               bridge, census_impl, report);
            }
            break;
        case VELO_AST_STRUCT_DECL:
        case VELO_AST_ENUM_DECL:
            check_methods(program, item, decls, diag_out, printer_program,
                          bridge, census_impl, report);
            break;
        default:
            break; /* IMPORT, CONST_DECL, PROTOCOL_DECL, SUM_DECL, ...: no
                    * TASK_DECL to round-trip here. */
        }
    }
    if (census_impl == VELO_AST_ROUNDTRIP_CENSUS_VELO) {
        opaque_census_fini();
    }
    return report_failures(report) == before;
}
