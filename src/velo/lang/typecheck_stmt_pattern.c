/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_stmt_pattern.c
 * @brief Checker: match patterns, refinement guards and the invariant self-use
 * rules.
 *
 * Refinement patterns and the predicate guards spliced for them, the
 * struct-invariant `self`-use rules, check_pattern and check_or_alt.
 */

#include <stdbool.h>
#include <stdio.h> /* snprintf */
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast_module.h" /* velo_ast_private_reaches */
#include "velo/lang/mangle.h"     /* the joint a minted capture is built on */
#include "velo/lang/mangle_reserved.h"
#include "velo/lang/token.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_derive_internal.h" /* derive_node */
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_macro_internal.h" /* macro_charge_copy */
#include "velo/lang/typecheck_stmt_internal.h"

/* A top-level capture of a FRESH subject (a call or a constructor, not a
 * name) is that value's one binding, so it owns it as an immutable local
 * does: its optional fields narrow under a None test (DEC-1399 a). */
static bool
capture_owns_subject(const tc_t *tc)
{
    const velo_ast_node_t *s = tc->match_subject;
    while (s != NULL && s->kind == VELO_AST_TRYPROP) {
        s = s->a;
    }
    return tc->match_depth == 0 && s != NULL && s->kind == VELO_AST_CALL;
}

/* The root of this match's subject below its field reads, element reads and
 * `!`, as the capture mutation diagnostic names it (tc_capture_root_t).
 * Asked before the capture's define, which may shadow that root. */
static tc_capture_root_t
capture_subject_root(tc_t *tc)
{
    const velo_ast_node_t *s = tc->match_subject;
    while (s != NULL &&
           (s->kind == VELO_AST_ATTR || s->kind == VELO_AST_INDEX ||
            s->kind == VELO_AST_TRYPROP)) {
        s = s->a;
    }
    if (s != NULL && s->kind == VELO_AST_CALL) {
        return TC_CAPTURE_OF_CALL;
    }
    if (s != NULL && s->kind == VELO_AST_IDENT) {
        const sym_t *root = sym_find(tc, s->text, s->text_len);
        if (root != NULL && root->flow.mutable) {
            return TC_CAPTURE_OF_MUT;
        }
    }
    return TC_CAPTURE_OF_OTHER;
}

/* Is @p pat a REFINEMENT pattern (`<Type> as <name>`)?
 *
 * ONE COPY of the question, because it is asked from two directions that must
 * not drift: check_pattern asks it to decide the BINDING TYPE, and the guard
 * splice asks it to decide whether there is a PREDICATE to run. A pattern
 * narrowed on one and not the other would bind a name at `Pos` with nothing
 * ever testing for `Pos`.
 *
 * The test is "@c a is a TYPE node", not the @c aux kind, because the kind is
 * EXPANDED AWAY to a plain capture by the first check (see check_pattern) and
 * one AST may be checked twice. It discriminates cleanly against every other
 * use of @c a on a pattern: a dotted struct pattern's is an IDENT (the module),
 * a literal pattern's is the literal expression. */
static bool
pattern_is_refine(const velo_ast_node_t *pat)
{
    return pat != NULL && pat->kind == VELO_AST_PATTERN && pat->a != NULL &&
           pat->a->kind == VELO_AST_TYPE;
}

/* A bare pattern name CAPTURES, so `case A:` over a sum binds a local `A`
 * and matches every value. Refuse it when @p pat's name is a type visible
 * here (a struct, sum, protocol or enum), pointing at the test the reader
 * meant. True when it failed the check. */
static bool
capture_names_type(tc_t *tc, const velo_ast_node_t *pat)
{
    const char *nm = pat->text;
    uint32_t len = pat->text_len;
    int n = (int)len;
    /* The hint leads: a diagnostic is capped near 160 bytes. */
    if (struct_lookup(tc, nm, len) != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                "write `case %.*s():` to test the struct; a bare pattern "
                "name '%.*s' captures anything",
                n, nm, n, nm);
        return true;
    }
    if (enum_lookup(tc, nm, len) != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                "name a member, `case %.*s.<MEMBER>:`; a bare pattern name "
                "'%.*s' captures anything",
                n, nm, n, nm);
        return true;
    }
    if (refine_lookup(tc, nm, len) != NULL ||
        protocol_lookup(tc, nm, len) != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                "write `case %.*s as <name>:` to test the type; a bare "
                "pattern name '%.*s' captures anything",
                n, nm, n, nm);
        return true;
    }
    if (sum_lookup(tc, nm, len) != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                "test each variant, `case V():`; a bare pattern name '%.*s' "
                "captures anything",
                n, nm);
        return true;
    }
    return false;
}

/* A bare pattern name spelled like a member of the enum @p subject is
 * matched against (`case RED:` over a Color) CAPTURES, and so matches every
 * value. Refuse it, pointing at the comparison. True when it failed. */
static bool
capture_names_member(tc_t *tc, type_t subject, const velo_ast_node_t *pat)
{
    if (subject.kind == TY_OPTIONAL && subject.elem != NULL) {
        subject = *subject.elem;
    }
    if (subject.kind != TY_ENUM || subject.sdecl == NULL ||
        enum_member_lookup(subject.sdecl, pat->text, pat->text_len) == NULL) {
        return false;
    }
    /* The enum's own name is the hint only where it is spelled that way
     * here; one reached through a module or an alias gets a placeholder. */
    const velo_ast_node_t *ed = subject.sdecl;
    if (enum_lookup(tc, ed->text, ed->text_len) == ed) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                "write `case %.*s.%.*s:` to compare; a bare pattern name "
                "'%.*s' captures anything",
                (int)ed->text_len, ed->text, (int)pat->text_len, pat->text,
                (int)pat->text_len, pat->text);
    } else {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                "write `case <Enum>.%.*s:` to compare; a bare pattern name "
                "'%.*s' captures anything",
                (int)pat->text_len, pat->text, (int)pat->text_len, pat->text);
    }
    return true;
}

/* Does @p pat contain a refinement pattern ANYWHERE — itself or nested?
 *
 * The fallible-match coverage rule needs this. That rule asks whether an arm
 * covers an error variant TOTALLY, and only an UNGUARDED arm does, because a
 * guard can fail at runtime and drop control into a capture arm typed at the
 * OK type. A refinement pattern IS such a guard, so an arm carrying one must
 * not count as covering.
 *
 * IT MUST ASK THE PATTERN, NOT `arm->b`. The splice mutates the guard, so a
 * test on `arm->b == NULL` gives a DIFFERENT answer before and after — and one
 * AST may be checked twice. MEASURED: the same program was accepted on the
 * first check and rejected on the second with "'TooBig' has no arm", about an
 * arm plainly present in the source. The pattern is the input that does not
 * change. */
bool
pattern_has_refine(const velo_ast_node_t *pat)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return false;
    }
    if (pattern_is_refine(pat)) {
        return true;
    }
    for (size_t i = 0; i < pat->items.count; i++) {
        if (pattern_has_refine(pat->items.items[i])) {
            return true;
        }
    }
    return false;
}

/* Rewrite every bare `self` in @p n to @p name, in place.
 *
 * A LEXEME rewrite rather than a node swap, which is safe precisely because of
 * what a refinement predicate is allowed to be: a call-free constant
 * expression (require_const_expr, checked at the declaration), so `self`
 * occurs only as a plain IDENT — never as a method receiver, and never
 * shadowed by an inner scope the language does not have here.
 *
 * The lexeme it points at is the source text of the pattern's bound name, so
 * it lives exactly as long as any other identifier's — no owned_texts entry is
 * needed. */
typedef struct {
    const char *name;
    uint32_t len;
} subst_self_t;

static velo_ast_visit_t
subst_self_visit(velo_ast_node_t **slot, void *ctx)
{
    const subst_self_t *r = ctx;
    velo_ast_node_t *n = *slot;
    if (n->kind == VELO_AST_IDENT && n->text_len == 4 &&
        memcmp(n->text, "self", 4) == 0) {
        n->text = r->name;
        n->text_len = r->len;
    }
    return VELO_AST_VISIT_DESCEND;
}

void
subst_self(velo_ast_node_t *n, const char *name, uint32_t len)
{
    subst_self_t r = {name, len};
    (void)velo_ast_visit_slots(&n, subst_self_visit, &r);
}

/* Un-refine every name @p pat bound through a refinement pattern, at the END of
 * its arm — so the narrowing does not OUTLIVE the arm that proved it.
 *
 * A capture goes into the FLAT scope and survives the match statement; for a
 * plain capture that is harmless, because the type it escapes with is the
 * subject's and is true of the value whatever happened. A REFINEMENT binding is
 * different in kind: its type IS the proof, and the proof holds only where the
 * predicate held. MEASURED before this existed, and both backends did it
 * (`PARITY ok`, which is exactly why parity could not catch it):
 *
 *     match -5:
 *         case Pos as p:
 *             return 0
 *         case _:
 *             print("no")
 *     return want(p)          # want takes a Pos. It got -5.
 *
 * ...and worse, an arm that is never even TRIED still binds: with `case 5:`
 * ahead of it, `want(p)` was handed a 0. So this cannot be fixed by reasoning
 * about which arm ran — the binding must simply not carry the refinement out.
 *
 * The name is left DEFINED, at the base. Removing it outright would change how
 * a plain capture behaves for no reason, and the base is the honest answer: the
 * value really is one of the base's, that much is always true.
 *
 * NOTE the shape this does NOT cover, and does not need to: a binding that
 * SHADOWS an outer variable is already restored by the match's own
 * snapshot/merge, since the name existed at entry. That is why a test written
 * with an outer `mut p: int` passes with this function absent — the hole is
 * only visible when the name is FRESH. */
void
unrefine_arm_bindings(tc_t *tc, const velo_ast_node_t *pat, int entry_count)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return;
    }
    if (pattern_is_refine(pat)) {
        sym_t *sym = sym_find(tc, pat->text, pat->text_len);
        /* ONLY AN ARM-FRESH NAME, told by the same INDEX rule sym_merge uses:
         * the table appends, so an entry at or above the branch point's count
         * was added inside this arm and one below it is a name that already
         * existed.
         *
         * Stripping unconditionally instead was a FALSE REJECTION on correct
         * code, and `sym_find` is flat so the two really are one symbol: an
         * outer `q: Pos` parameter with a `case Pos as q:` arm LAST in the
         * match came out as a plain int, and `want(q)` — a call the parameter
         * alone justifies — failed to compile. It only showed when the refine
         * arm was last, because any later arm's sym_restore put the outer type
         * back before the merge; that is also why a test written with a
         * trailing `case _:` cannot see it.
         *
         * A pre-existing name needs nothing done to it: whatever the arm bound
         * is reconciled against the entry state by sym_merge, which poisons a
         * genuine disagreement (an outer `int` rebound at `Pos`) and leaves an
         * agreement alone. */
        if (sym != NULL && (int)(sym - tc->syms) >= entry_count) {
            sym->flow.ty.refine = NULL;
        }
    }
    for (size_t i = 0; i < pat->items.count; i++) {
        unrefine_arm_bindings(tc, pat->items.items[i], entry_count);
    }
}

/* Can struct pattern @p pat never match @p subject in THIS generic clone?
 * The subject is a concrete struct (the clone's `T`) and @p pat names a
 * different struct, so it is dead for this instantiation (and live for
 * another -- the reason a clone is exempt from "can never match",
 * check_pattern). Only a clone: outside one, the same shape is the checker
 * error. Inside a clone a sum / protocol / fallible subject is not folded
 * here. */
static bool
struct_pat_dead_in_clone(const tc_t *tc, type_t subject,
                         const velo_ast_node_t *pat)
{
    if (!tc->in_mono_clone || subject.kind != TY_STRUCT ||
        subject.sdecl == NULL || pat == NULL || pat->kind != VELO_AST_PATTERN ||
        pat->aux != VELO_AST_PAT_STRUCT) {
        return false;
    }
    const velo_ast_node_t *pdecl = tc_pattern_struct_decl(tc, pat);
    /* A GENERIC struct pattern is resolved against the subject by
     * check_pattern (resolve_struct_pattern: its clone, or an instance); this
     * by-name lookup is not that rule, so it is never folded on its own say
     * (it keeps the gate's decline). */
    return pdecl != NULL && pdecl != subject.sdecl &&
           !velo_ast_decl_is_generic(pdecl);
}

/* can @p arm of a `match` never fire in THIS generic clone? Its top-level
 * pattern is a struct pattern dead for the clone's subject
 * (struct_pat_dead_in_clone), or an or-pattern whose every alternative is.
 * A nested pattern is left alone (the C gate still declines it). */
bool
match_arm_dead_in_clone(const tc_t *tc, type_t subject,
                        const velo_ast_node_t *arm)
{
    const velo_ast_node_t *pat = arm->a;
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return false;
    }
    if (pat->aux != VELO_AST_PAT_OR) {
        return struct_pat_dead_in_clone(tc, subject, pat);
    }
    for (size_t i = 0; i < pat->items.count; i++) {
        if (!struct_pat_dead_in_clone(tc, subject, pat->items.items[i])) {
            return false;
        }
    }
    return pat->items.count > 0;
}

/* @ref fold_dead_or_alts (typecheck_stmt_internal.h). */
void
fold_dead_or_alts(tc_t *tc, type_t subject, velo_ast_node_t *arm)
{
    velo_ast_node_t *pat = arm->a;
    if (pat == NULL || pat->kind != VELO_AST_PATTERN ||
        pat->aux != VELO_AST_PAT_OR) {
        return;
    }
    size_t out = 0;
    for (size_t i = 0; i < pat->items.count; i++) {
        velo_ast_node_t *alt = pat->items.items[i];
        if (struct_pat_dead_in_clone(tc, subject, alt)) {
            if (!velo_ast_own((velo_ast_node_t *)tc->program, alt)) {
                for (; i < pat->items.count; i++) {
                    pat->items.items[out++] = pat->items.items[i];
                }
                pat->items.count = out;
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, pat, "out of memory");
                return;
            }
            continue;
        }
        pat->items.items[out++] = alt;
    }
    pat->items.count = out;
}

/* Remove the arms of @p match flagged in @p dead from its list, so no backend
 * ever sees an arm its clone cannot match: the capture and
 * binding walkers of the C backend know nothing of a clone's subject, so a
 * dead arm's captures were emitted as unused variables. The removed arms are
 * ORPHANED to the program (freed with it), never freed here -- a recorded
 * type or a later pass may still point into them (expand_meta_if's rule).
 * A match in which EVERY arm is dead is left whole: removing them all would
 * turn "no arm fired, fall through" into a match with no cases (which the
 * checker rejects on its next pass), and native keeps declining that one. */
void
fold_dead_match_arms(tc_t *tc, velo_ast_node_t *match, const bool *dead,
                     size_t n_dead)
{
    if (n_dead == 0 || n_dead >= match->items.count) {
        return;
    }
    size_t n = match->items.count;
    size_t out = 0;
    for (size_t i = 0; i < n; i++) {
        if (dead[i]) {
            if (!velo_ast_own((velo_ast_node_t *)tc->program,
                              match->items.items[i])) {
                /* Keep this arm and every later one in the list (an arm is
                 * never both owned and listed), then fail. */
                for (; i < n; i++) {
                    match->items.items[out++] = match->items.items[i];
                }
                match->items.count = out;
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, match, "out of memory");
                return;
            }
            continue;
        }
        match->items.items[out++] = match->items.items[i];
    }
    match->items.count = out;
}

/* Does @p n read a free name spelled @p name? The HYGIENE test for the `as`
 * binding.
 *
 * SUBSTITUTION IS UNHYGIENIC, and the danger is not what `self` can be — it is
 * what the SUBSTITUTED NAME collides with. A predicate's other free names are
 * not all folded away before the clone: a const reference is (fold_const_ref
 * rewrites it in place, which is what makes cross-module predicates work), but
 * an ENUM TYPE NAME is not. So the bound name can capture one, and the arm then
 * runs a DIFFERENT predicate than the one written:
 *
 *     type NotRed = Color where self != Color.RED
 *     ...
 *     case NotRed as Color:        # binds a local named `Color`
 *
 * clones to `Color != Color.RED` — `Color` now the LOCAL, which WOULD read a
 * member off the bound value instead of off the enum (over this enum base the
 * checker then rejects it for an unrelated reason; the SILENT form is
 * refine_pat_capture_silently_changes_the_predicate, where a false
 * `Color.RED == Color.BLUE` becomes a true `p.RED == p.BLUE`). MEASURED on the
 * struct-base spelling this example carried before slice 4a rejected it: the
 * arm was taken and a violating value reached a task taking a `NotRed`.
 * Renaming the
 * binding to `q` gave the right answer, so the whole soundness claim of the
 * slice turned on a choice of identifier — silently, with both backends
 * agreeing, which is exactly the class parity cannot see.
 *
 * Rejecting is right rather than merely easy: the binding is a LOCAL and a
 * local shadows every module-level name, so any collision here IS a capture.
 * There is no legitimate reading to preserve.
 *
 * Scanned on the DECLARATION's predicate, which is never substituted (the
 * splice clones first), so an occurrence of the bound name there is the user's
 * own. An ATTRIBUTE name is deliberately not a hit — `Color.RED` holds "RED"
 * as the ATTR's text, not as an IDENT, and binding `as RED` shadows nothing
 * because the lookup goes through the base. */
/* Is a value of type @p t carried BY VALUE — so that a binding of it cannot be
 * changed by anything else holding the "same" value?
 *
 * THIS IS THE AXIS THE REFINEMENT GUARANTEE RUNS ON. A refinement is proved
 * once and then ridden by a binding; that is sound exactly when the binding
 * carries the value, and unsound when it carries a REFERENCE someone else can
 * still write through.
 *
 * STATED AS A WHITELIST, and a reviewer is the reason. The rule keyed on
 * `TY_STRUCT` first, on the measured-but-WRONG belief that a container's
 * predicate could say nothing about it. Two routes say plenty without naming a
 * field — `7 in self`, and `self != [7]` (require_const_expr admits aggregate
 * literals, and container equality is defined) — so a `List` base had the
 * identical escape: MEASURED, `xs[0] = 1` after the check produced a
 * `HasSeven` with no 7. The generalisation came from ONE probe,
 * `where self != []`, whose real complaint was the EMPTY literal's element
 * type ("not defined for List[int] and List[ANY]") and not container
 * comparison at all.
 *
 * A TUPLE IS IMMUTABLE AND STILL NOT ENOUGH by itself: `t[0] = 9` is rejected,
 * but a tuple HOLDING a list is invalidated through the list (measured), so
 * the test recurses into its positions. That is also why this is a predicate
 * rather than a kind list — a future reference kind lands on the safe side
 * without anyone having to remember it. */
bool
type_is_by_value(type_t t)
{
    switch (t.kind) {
    case TY_INT:
    case TY_FLOAT:
    case TY_BOOL:
    case TY_CHAR:
    case TY_STRING: /* immutable: every str operation returns a new one */
    case TY_ENUM:   /* a named int */
        return true;
    case TY_TUPLE:
        for (uint32_t i = 0; t.elems != NULL && i < t.nelems; i++) {
            if (t.elems[i] == NULL || !type_is_by_value(*t.elems[i])) {
                return false;
            }
        }
        return t.elems != NULL && t.nelems > 0;
    default:
        /* Everything else takes the safe answer, including the kinds that are
         * safe only by accident today (a sum and a protocol expose no field a
         * predicate can reach, and `str()` rejects both). Being on this side
         * costs them nothing: a predicate that cannot say anything about a
         * value loses nothing by being told not to. */
        return false;
    }
}

/* Is @p n the candidate itself (`self`)? */
bool
node_is_self(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_IDENT && n->text_len == 4 &&
           memcmp(n->text, "self", 4) == 0;
}

/* The first use of `self` in @p node that a BY-REFERENCE refinement may not
 * make, or NULL if every use is one it may.
 *
 * STATED POSITIVELY — `self` may appear ONLY as an operand of `==`/`!=`
 * against `None` — and that is the point rather than a style. The rule this
 * replaced enumerated the unsound READS (`self.x`, and `self.i` inside a
 * nested `self.i.x`), and a reviewer got straight past it:
 *
 *     type Good = P where str(self) == "ok"
 *
 * `require_const_expr` admits the conversions, `str()` of a struct dispatches
 * the user's `__str__`, and `__str__` reads fields. No attribute on `self` is
 * written anywhere, so a blacklist sees nothing — and the same `p.x = -5`
 * escape works (MEASURED: `want(g: Good)` received -5). It also breached the
 * "may not call" restriction by the back door: a `__str__` containing a
 * `print` RAN inside a match arm's test.
 *
 * A whitelist cannot be got past that way. It admits exactly what is sound —
 * a test of the REFERENCE, which the binding carries by value — and refuses
 * everything that reads THROUGH it, including whatever dunder-dispatching
 * form is added next.
 *
 * Checked BEFORE the predicate is type-checked, which keeps the diagnostic on
 * the node the USER wrote and puts the rule where require_const_expr — the
 * other shape rule over the same tree — already is. (The narrower reason first
 * given for the placement was overstated, and a reviewer measured it:
 * check_expr's `==` rewrite fires only when BOTH operands are structs of the
 * same declaration, so `self != None` is never rewritten. The `__eq__`-named
 * field is reachable only through `self == self`, which
 * this whitelist refuses outright.) */
static velo_ast_visit_t
byref_self_use_visit(const velo_ast_node_t *node, void *ctx)
{
    if (node_is_self(node)) {
        /* reached without passing the None guard below */
        *(const velo_ast_node_t **)ctx = node;
        return VELO_AST_VISIT_STOP;
    }
    if (node->kind == VELO_AST_BINARY &&
        (node->op == VELO_TOK_EQ || node->op == VELO_TOK_NE)) {
        bool self_none = (node_is_self(node->a) && node->b != NULL &&
                          node->b->kind == VELO_AST_NONE) ||
                         (node_is_self(node->b) && node->a != NULL &&
                          node->a->kind == VELO_AST_NONE);
        if (self_none) {
            /* Both operands are `self` and `None`; neither can hold anything
             * else, so the whole comparison is settled here. */
            return VELO_AST_VISIT_SKIP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

const velo_ast_node_t *
byref_predicate_illegal_self_use(const velo_ast_node_t *node)
{
    const velo_ast_node_t *hit = NULL;
    (void)velo_ast_visit(node, byref_self_use_visit, (void *)&hit);
    return hit;
}

/* Is @p n the base of a read that starts at `self`? (`self`, `self.f`,
 * `self.f.g`, …) — the test the index rule keys on. */
static bool
node_roots_at_self(const velo_ast_node_t *n)
{
    if (n == NULL) {
        return false;
    }
    if (node_is_self(n)) {
        return true;
    }
    if (n->kind == VELO_AST_ATTR || n->kind == VELO_AST_INDEX ||
        n->kind == VELO_AST_SLICE) {
        return node_roots_at_self(n->a);
    }
    return false;
}

/* Walk a struct invariant's predicate for an illegal use of `self`, reporting
 * the first through @p at and @p what.
 *
 * STATED AS A WHITELIST, and for the reason slice 4a's rule had to be restated
 * as one: an invariant is a SOUNDNESS rule, and a list of forbidden reads is a
 * list somebody gets past — `str(self)` got past exactly such a list one slice
 * ago by dispatching a `__str__` that read the fields with no `self.x` written
 * anywhere.
 *
 * WHAT IS ADMITTED: `self` may appear ONLY as the immediate base of an
 * attribute read naming one of this struct's OWN fields, and that field must
 * be carried BY VALUE (type_is_by_value, slice 4a's axis). Everything else —
 * a bare `self`, a read through a by-reference field, a nested `self.a.b`, an
 * index — is refused.
 *
 * BY-VALUE IS THE WHOLE SOUNDNESS ARGUMENT, restated one level in. The
 * invariant is re-established at every check point by looking at what the
 * struct's fields hold; that is a decidable question exactly when the field's
 * value is the field's own. A `List` field is a reference, so `7 in self.xs`
 * could be falsified by an alias holding the same list with the struct never
 * touched — which no check point on the STRUCT could see. Constrain the
 * element type instead.
 *
 * The predicate's own SHAPE (no calls, so it cannot act, fail or park) is
 * require_const_expr's job, exactly as it is for a refinement's; this adds
 * only the `self` rule. */
inv_use_t
invariant_illegal_self_use(tc_t *tc, const velo_ast_node_t *sd,
                           const velo_ast_node_t *n, const velo_ast_node_t **at,
                           const char **what, uint32_t *what_len)
{
    if (n == NULL) {
        return INV_USE_OK;
    }
    if ((n->kind == VELO_AST_INDEX || n->kind == VELO_AST_SLICE) &&
        node_roots_at_self(n->a)) {
        *at = n;
        return INV_USE_INDEX;
    }
    if (n->kind == VELO_AST_ATTR && node_is_self(n->a)) {
        const velo_ast_node_t *f = NULL;
        for (size_t i = 0; i < sd->items.count; i++) {
            const velo_ast_node_t *cand = sd->items.items[i];
            if (cand->text_len == n->text_len &&
                memcmp(cand->text, n->text, n->text_len) == 0) {
                f = cand;
                break;
            }
        }
        *at = n;
        *what = n->text;
        *what_len = n->text_len;
        if (f == NULL) {
            return INV_USE_NO_SUCH_FIELD;
        }
        /* The struct's own module and (fenced-empty) type-param scope: a field
         * annotation names types from where the STRUCT is written. */
        uint16_t saved = tc->cur_mod;
        const velo_ast_node_t *saved_tp = tc->tparam_scope;
        tc->cur_mod = sd->mod_id;
        tc->tparam_scope = sd->c;
        type_t ft = tc_field_type(tc, f);
        tc->cur_mod = saved;
        tc->tparam_scope = saved_tp;
        if (!type_is_by_value(ft)) {
            return INV_USE_BYREF_FIELD;
        }
        /* Accounted for — do NOT descend into `n->a`, which is the very `self`
         * this arm just legitimised. */
        return INV_USE_OK;
    }
    if (n->kind == VELO_AST_ATTR && node_roots_at_self(n->a)) {
        *at = n;
        return INV_USE_NESTED;
    }
    if (node_is_self(n)) {
        *at = n;
        return INV_USE_BARE_SELF;
    }
    inv_use_t hit =
        invariant_illegal_self_use(tc, sd, n->a, at, what, what_len);
    if (hit == INV_USE_OK) {
        hit = invariant_illegal_self_use(tc, sd, n->b, at, what, what_len);
    }
    if (hit == INV_USE_OK) {
        hit = invariant_illegal_self_use(tc, sd, n->c, at, what, what_len);
    }
    for (size_t i = 0; hit == INV_USE_OK && i < n->items.count; i++) {
        hit = invariant_illegal_self_use(tc, sd, n->items.items[i], at, what,
                                         what_len);
    }
    return hit;
}

typedef struct {
    const char *name;
    uint32_t len;
} predicate_reads_name_q_t;

static velo_ast_visit_t
predicate_reads_name_visit(const velo_ast_node_t *n, void *ctx)
{
    const char *name = ((predicate_reads_name_q_t *)ctx)->name;
    uint32_t len = ((predicate_reads_name_q_t *)ctx)->len;
    if (n->kind == VELO_AST_IDENT && n->text_len == len &&
        memcmp(n->text, name, len) == 0) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
predicate_reads_name(const velo_ast_node_t *n, const char *name, uint32_t len)
{
    predicate_reads_name_q_t q = {name, len};
    return velo_ast_visit(n, predicate_reads_name_visit, &q);
}

/* Splice a refinement pattern's PREDICATE onto its arm's guard.
 * @p arm is the MATCH_CASE; a no-op unless its pattern is a
 * refinement one.
 *
 *   case Pos as p:            =>   pattern = capture `p`
 *                                  guard   = <Pos's predicate>[self := p]
 *   case Pos as p if <g>:     =>   guard   = <predicate>[self := p] and <g>
 *
 * THE PREDICATE COMES FIRST, and that ORDER is load-bearing rather than
 * cosmetic: `and` short-circuits on both backends (compile_logical in the VM,
 * `&&` in the emitted C), so a user guard that treats `p` AS a `Pos` — passing
 * it to a task that takes one — runs only once the predicate has said it is
 * one. Written the other way round the user guard would see an unverified
 * value at the refined type, which is unsound.
 *
 * Substituting is a LEXEME REWRITE, not a node replacement: `self` can only
 * appear as a bare IDENT here (the predicate is a call-free const expression,
 * so there is no receiver position), and the bound name's lexeme lives in the
 * source exactly as any other identifier's does.
 *
 * Positions are stamped to the CASE. The predicate itself was already checked
 * at its declaration, so a diagnostic arising from this clone comes from the
 * substitution's context and belongs at the `case`, not at a declaration the
 * reader may not even have open.
 *
 * THE CLONE IS MODULE-NEUTRAL, which is why a refinement imported from another
 * module needs no scope juggling here. The predicate pass runs before any body
 * is checked and folds a const reference IN PLACE (fold_const_ref), so by the
 * time this clones it, a `where self >= MIN` written against the declaring
 * module's const is already `self >= 10`. Verified cross-module, bare and
 * dotted: the emitted guard reads `b >= 10`.
 *
 * @c flag makes it idempotent — see the kind's doc for why one AST may be
 * checked twice. */
static bool
splice_one_refine_pred(tc_t *tc, velo_ast_node_t *pat, velo_ast_node_t *arm)
{
    type_t ref = ty_from_annotation(tc, pat->a);
    if (tc->failed || ref.refine == NULL) {
        return false; /* refine_pattern_type has already reported it */
    }
    if (!macro_charge_copy(tc, pat, ref.refine->b,
                           "refinement predicates spliced into case arms")) {
        return false;
    }
    velo_ast_node_t *pred = velo_ast_clone(ref.refine->b);
    if (pred == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, pat, "out of memory");
        return false;
    }
    subst_self(pred, pat->text, pat->text_len);
    velo_ast_stamp_position(pred, pat->line, pat->col);
    if (arm->b != NULL) {
        velo_ast_node_t *conj = calloc(1, sizeof(*conj));
        if (conj == NULL) {
            velo_ast_free(pred);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, pat, "out of memory");
            return false;
        }
        conj->kind = VELO_AST_BINARY;
        conj->line = pat->line;
        conj->col = pat->col;
        conj->aux = -1;
        conj->op = VELO_TOK_KW_AND;
        conj->a = pred;
        conj->b = arm->b;
        conj->mod_id = arm->mod_id;
        arm->b = conj;
    } else {
        arm->b = pred;
    }
    pat->flag = true;
    return true;
}

/* Splice EVERY refinement pattern in @p arm's pattern, nested ones included.
 *
 * THE WALK IS THE WHOLE POINT, and a top-level-only version is not a smaller
 * version of this — it is UNSOUND. MEASURED before this walked: `case P(Pos as
 * a, b):` matched `P(-3, 2)`, bound `a` at `Pos`, and handed -3 to a task
 * taking a `Pos`. A pattern nests, so the form nests with it, and every place
 * a sub-pattern can appear (a struct's fields, a sequence's elements, a
 * mapping's values) is a place a refinement can.
 *
 * Sub-patterns live in @c items and nowhere else — @c a is the TYPE node here
 * and the module IDENT on a dotted struct pattern, never a sub-pattern — so
 * the walk recurses through @c items only, and the kind test at the top skips
 * a mapping's interleaved KEY expressions. An or-pattern's alternative cannot
 * hold a refinement (check_or_pattern), so nothing there can be one.
 *
 * Each predicate is PREPENDED, so however many there are they all precede the
 * user's guard, which is the ordering property splice_one_refine_pred exists
 * to keep. The order AMONG the predicates is deliberately UNSPECIFIED (each
 * prepend pushes the previous one down, so it currently comes out reversed
 * relative to source). Nothing may depend on it: they are call-free constant
 * expressions, so which runs first is unobservable — except that a struct-base
 * predicate can raise (`self.x > 0` on a None), and then WHICH error surfaces
 * follows this order. Fix the order here if that is ever made to matter.
 *
 * Returns whether anything was spliced, which the caller needs to know: only
 * then is there a CONJUNCTION to re-check, and re-checking every ordinary
 * guarded arm to no purpose is a cost every program would pay. */
bool
splice_refine_guard(tc_t *tc, velo_ast_node_t *pat, velo_ast_node_t *arm)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN || tc->failed) {
        return false;
    }
    bool spliced = false;
    if (pattern_is_refine(pat) && !pat->flag) {
        /* The RETURN says it, not `!tc->failed`: every early exit above is a
         * path that spliced nothing, and one of them (a resolve that yields no
         * refinement) does not set `failed` either. Inferring it from the
         * failure flag would report a splice that did not happen, and the
         * caller would then hand check_expr a guard that is still NULL. */
        spliced = splice_one_refine_pred(tc, pat, arm);
    }
    for (size_t i = 0; i < pat->items.count; i++) {
        spliced |= splice_refine_guard(tc, pat->items.items[i], arm);
    }
    return spliced;
}

/* The type a refinement pattern (`case Pos as p:`) binds its name at, and the
 * one place the form's rules live. @p pat is the PATTERN node, its @c a the
 * type node naming the refinement.
 *
 * Two rules, and the second is the one that keeps the form honest:
 *
 *  - THE NAME MUST BE A REFINEMENT. A struct or a sum reached this way would
 *    read as a type TEST, which this is not — the arm's test is the predicate,
 *    and a non-refined type has none. Rejecting is not a limitation to lift
 *    later without thought: `case SomeStruct as s:` would need a runtime tag,
 *    which the static-typing invariant does not have.
 *
 *  - THE SUBJECT MUST ALREADY BE A BASE VALUE, same KIND and all. The pattern
 *    asks "is this value one of the base's values that also satisfies the
 *    predicate?", so a subject that is not a base value can never be one — a
 *    str subject tested against `type Pos = int where …` is a mistake, not a
 *    never-matching arm. Note the direction: `assignable(subject, base)` is
 *    the OUT direction slice 1 leaves free, so a subject that is itself
 *    refined (`Neg`) passes and may be re-tested for `Pos`, which is right.
 *
 *    THE KIND TEST IS NOT REDUNDANT WITH `assignable`, AND OMITTING IT MADE
 *    THE BACKENDS DISAGREE. `assignable` also admits the implicit int->float
 *    widening, whose other half is `mark_widen` — nothing here marks it, so
 *    the VM kept an INT tag in the slot while the C backend declared a
 *    `double` and let C convert. MEASURED: `type Frac = float where self >
 *    0.5` against an `int` 3 subject gave `PARITY DIVERGE`, native taking the
 *    arm and the VM falling through. A narrowing must not be a conversion
 *    site; if int->float narrowing is ever wanted it needs the widening
 *    marked and both backends converting, which is a deliberate change and
 *    not this one. Every other cross-kind subject (enum, char, bool,
 *    float->int) `assignable` already refused; only the numeric promotion
 *    slipped through.
 *
 * The binding is at the REFINEMENT, and that is the whole point of the form —
 * it is what makes a refined value constructible at all. It is sound because
 * `p` is a NEW immutable name (DEC-WIDEN's reasoning): the refinement rides a
 * VALUE, not a flow fact about an existing variable, so nothing can invalidate
 * it and no control-flow analysis is needed. */
static type_t
refine_pattern_type(tc_t *tc, type_t subject, const velo_ast_node_t *pat)
{
    type_t ref = ty_from_annotation(tc, pat->a);
    if (tc->failed) {
        return subject;
    }
    if (ref.refine == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                "'%s' is not a refinement type — `<Type> as <name>` narrows to "
                "a `type X = B where …`",
                tn(ref));
        return subject;
    }
    type_t base = ref;
    base.refine = NULL;
    if (subject.kind != base.kind || !assignable(subject, base)) {
        /* STATES THE RULE, and does not promise a conversion. "can never be a
         * Frac" was simply false for an int 3 — it can, once converted. But
         * prescribing a conversion is wrong for the other half of this arm: a
         * str subject against a refinement of int is a mistake, not something
         * `int(s)` is waiting to fix. What is true in both cases is that a
         * NARROWING TESTS AND DOES NOT CONVERT, so the subject has to arrive
         * as the base already. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                "a narrowing tests rather than converts: the subject must "
                "already be %s (got %s); %s refines %s",
                tn(base), tn(subject), tn(ref), tn(base));
        return subject;
    }
    /* HYGIENE. The predicate is cloned with the bound name substituted for
     * `self`, so a bound name the predicate ALSO reads would capture it and
     * silently change what the arm tests. */
    if (predicate_reads_name(ref.refine->b, pat->text, pat->text_len)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                "the name bound by `as` shadows '%.*s', which %s's predicate "
                "reads — bind a different name",
                (int)pat->text_len, pat->text, tn(ref));
        return subject;
    }
    return ref;
}

/* Does refinement-shaped @p pat (`<Type> as <name>`) name a STRUCT (into
 * @p *out)? Then it is a VARIANT pattern, not a refinement:
 * variant_pattern_rewrite's to judge. */
static bool
pattern_names_struct(tc_t *tc, const velo_ast_node_t *pat, type_t *out)
{
    *out = ty_from_annotation(tc, pat->a);
    return !tc->failed && out->kind == TY_STRUCT && out->refine == NULL &&
           out->sdecl != NULL;
}

const velo_ast_node_t *
tc_variant_as_decl(tc_t *tc, const velo_ast_node_t *pat)
{
    type_t vt;
    if (!pattern_is_refine(pat) || !pattern_names_struct(tc, pat, &vt)) {
        return NULL;
    }
    return vt.sdecl;
}

/* A VARIANT PATTERN (`case Element as el:`): over a SUM subject, the test that
 * the value is that struct variant, binding the SAME object (no copy) at the
 * variant's type. The variant test is the test, so no predicate is needed.
 *
 * REWRITTEN IN PLACE into the struct pattern both backends already lower, one
 * `_` per field, with the binding hung on @c b as an ordinary CAPTURE node:
 *
 *     case N as n:      =>   case N(_, _)   with b = the capture `n`
 *
 * so the tag test, nesting and the None guard are the struct pattern's, and
 * every walker that descends a node's children meets the capture. A backend
 * binds @c b to the struct pointer the test just proved. A dotted
 * `mod.N as n` keeps its module IDENT on @c a, as a dotted struct pattern
 * does. The rewrite runs once; a re-check meets the struct pattern. */
static void
variant_pattern_rewrite(tc_t *tc, type_t subject, velo_ast_node_t *pat)
{
    type_t vt = ty_from_annotation(tc, pat->a);
    if (tc->failed) {
        return;
    }
    /* Inside a generic CLONE the subject is one instantiation of a `T` the
     * body is fine for in others: the rewritten struct pattern takes the
     * struct pattern's clone rules (a dead arm folds), so neither refusal
     * below applies there. */
    bool lone_err = tc->err_variant_arm && tc->match_depth == 0 &&
                    subject.kind == TY_STRUCT && subject.sdecl == vt.sdecl;
    const bool proto = subject.kind == TY_PROTOCOL && subject.sdecl != NULL;
    if (!tc->in_mono_clone && !lone_err && !proto &&
        (subject.kind != TY_SUM || subject.sdecl == NULL)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                "'%s' is a struct: `%s as <name>` tests a variant of a sum "
                "or protocol subject, and this one is %s",
                tn(vt), tn(vt), tn(subject));
        return;
    }
    const velo_ast_node_t *sdecl = vt.sdecl;
    if (!tc->in_mono_clone && proto &&
        !struct_satisfies_protocol(sdecl, subject.sdecl)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                "'%s' does not satisfy protocol %s, so `%s as <name>` can "
                "never match",
                tn(vt), tn(subject), tn(vt));
        return;
    }
    if (!tc->in_mono_clone && !lone_err && !proto &&
        !struct_in_sum(subject.sdecl, sdecl)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                "'%s' is not a variant of sum type %s, so `%s as <name>` "
                "can never match",
                tn(vt), tn(subject), tn(vt));
        return;
    }
    velo_ast_node_t *cap =
        derive_named(VELO_AST_PATTERN, pat, pat->text, pat->text_len);
    if (cap == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, pat, "out of memory");
        return;
    }
    cap->aux = VELO_AST_PAT_CAPTURE;
    for (size_t i = 0; i < sdecl->items.count; i++) {
        velo_ast_node_t *w = derive_node(VELO_AST_PATTERN, pat);
        if (w == NULL) {
            velo_ast_free(cap);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, pat, "out of memory");
            return;
        }
        w->aux = VELO_AST_PAT_WILDCARD;
        if (!ast_items_append(&pat->items, w)) {
            velo_ast_free(w);
            velo_ast_free(cap);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, pat, "out of memory");
            return;
        }
    }
    velo_ast_node_t *ty = pat->a;
    pat->aux = VELO_AST_PAT_STRUCT;
    pat->text = ty->text;
    pat->text_len = ty->text_len;
    /* A dotted name's qualifier is a TYPE node; a dotted struct pattern
     * carries its module as an IDENT (and a TYPE in `a` reads as a
     * refinement, pattern_is_refine). */
    pat->a = ty->a;
    ty->a = NULL;
    if (pat->a != NULL) {
        pat->a->kind = VELO_AST_IDENT;
    }
    pat->b = cap;
    velo_ast_free(ty);
}

/* OPTIONAL VALUE PATTERNS. A literal (`None` included), or an or-pattern of
 * literals, tested against a `T | None` value has no pattern form of its own
 * on either backend; it is the guard it means:
 *
 *     case P(None | 0):        =>   case P(t) if t == None or t == 0:
 *
 * Each alternative is the pattern's own `==`, the None test first. A value
 * pattern binds nothing, so the minted name (on the internal joint, which no
 * source can spell) hides no name a reader wrote. The guard runs after the
 * whole pattern matched and before the user's guard, as a pattern's own tests
 * do; it is pure, so the order among them is unobservable. The rewrite is in
 * place and once (the provisional pass leaves the tree alone), so a re-check
 * meets an ordinary capture and guard. */
static bool
opt_value_literal(const velo_ast_node_t *alt)
{
    return alt != NULL && alt->kind == VELO_AST_PATTERN &&
           alt->aux == VELO_AST_PAT_LITERAL && alt->a != NULL;
}

/* Is @p pat a value pattern: a literal, or an or-pattern of literals? */
static bool
opt_value_pattern(const velo_ast_node_t *pat)
{
    if (opt_value_literal(pat)) {
        return true;
    }
    if (pat == NULL || pat->kind != VELO_AST_PATTERN ||
        pat->aux != VELO_AST_PAT_OR || pat->items.count == 0) {
        return false;
    }
    for (size_t i = 0; i < pat->items.count; i++) {
        if (!opt_value_literal(pat->items.items[i])) {
            return false;
        }
    }
    return true;
}

/* Is @p subject an optional whose payload a value guard compares with `==`:
 * a scalar, a string, bytes or an enum? (`None` alone compares with any.) */
static bool
opt_value_subject(type_t subject)
{
    if (subject.kind != TY_OPTIONAL || subject.elem == NULL) {
        return false;
    }
    switch (subject.elem->kind) {
    case TY_INT:
    case TY_FLOAT:
    case TY_BOOL:
    case TY_CHAR:
    case TY_STRING:
    case TY_BYTES:
    case TY_ENUM:
        return true;
    default:
        return false;
    }
}

/* `<name> == <lit>`, taking @p lit. */
static velo_ast_node_t *
opt_value_eq(tc_t *tc, const velo_ast_node_t *pat, velo_ast_node_t *lit)
{
    velo_ast_node_t *eq = derive_node(VELO_AST_BINARY, lit);
    velo_ast_node_t *id =
        derive_named(VELO_AST_IDENT, pat, pat->text, pat->text_len);
    if (eq == NULL || id == NULL) {
        free(eq);
        free(id);
        velo_ast_free(lit);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, pat, "out of memory");
        return NULL;
    }
    eq->op = VELO_TOK_EQ;
    eq->a = id;
    eq->b = lit;
    return eq;
}

/* `<l> or <r>` (or `<l> and <r>`), taking both; NULL after failing. */
static velo_ast_node_t *
opt_join(tc_t *tc, velo_token_kind_t op, velo_ast_node_t *l, velo_ast_node_t *r)
{
    if (l == NULL || r == NULL) {
        velo_ast_free(l);
        velo_ast_free(r);
        return NULL;
    }
    velo_ast_node_t *j = derive_node(VELO_AST_BINARY, l);
    if (j == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, l, "out of memory");
        velo_ast_free(l);
        velo_ast_free(r);
        return NULL;
    }
    j->op = op;
    j->a = l;
    j->b = r;
    return j;
}

velo_ast_node_t *
tc_join_guard(tc_t *tc, velo_ast_node_t *first, velo_ast_node_t *then)
{
    return opt_join(tc, VELO_TOK_KW_AND, first, then);
}

/* Rewrite value pattern @p pat into a capture of a minted name and return the
 * guard it means (NULL after failing). The None alternative leads, so
 * tc_match_arm_takes_none can read the guard back. */
static velo_ast_node_t *
opt_value_capture(tc_t *tc, velo_ast_node_t *pat)
{
    char nm[32];
    int nlen = snprintf(nm, sizeof nm, "case" VELO_MANGLE_JOINT_INTERNAL "%u",
                        tc->optpat_seq++);
    const char *text =
        velo_ast_own_text((velo_ast_node_t *)tc->program, nm, (size_t)nlen);
    if (text == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, pat, "out of memory");
        return NULL;
    }
    velo_ast_list_t alts = pat->items;
    velo_ast_node_t *single = pat->aux == VELO_AST_PAT_LITERAL ? pat->a : NULL;
    pat->items = (velo_ast_list_t){0};
    pat->a = NULL;
    pat->aux = VELO_AST_PAT_CAPTURE;
    pat->text = text;
    pat->text_len = (uint32_t)nlen;
    if (single != NULL) {
        return opt_value_eq(tc, pat, single);
    }
    velo_ast_node_t *none = NULL;
    velo_ast_node_t *rest = NULL;
    for (size_t i = 0; i < alts.count; i++) {
        velo_ast_node_t *alt = alts.items[i];
        velo_ast_node_t *lit = alt->a;
        alt->a = NULL;
        velo_ast_free(alt);
        if (tc->failed) {
            velo_ast_free(lit);
            continue;
        }
        bool is_none = lit->kind == VELO_AST_NONE;
        velo_ast_node_t *eq = opt_value_eq(tc, pat, lit);
        if (is_none && none == NULL) {
            none = eq;
        } else {
            rest = rest == NULL ? eq : opt_join(tc, VELO_TOK_KW_OR, rest, eq);
        }
    }
    free((void *)alts.items);
    if (tc->failed) {
        velo_ast_free(none);
        velo_ast_free(rest);
        return NULL;
    }
    if (none == NULL) {
        return rest;
    }
    return rest == NULL ? none : opt_join(tc, VELO_TOK_KW_OR, none, rest);
}

/* Queue @p g on the arm's guard (tc->opt_guard), conjoined in source order. */
static void
opt_guard_add(tc_t *tc, velo_ast_node_t *g)
{
    if (g == NULL) {
        return;
    }
    tc->opt_guard = tc->opt_guard == NULL
                        ? g
                        : opt_join(tc, VELO_TOK_KW_AND, tc->opt_guard, g);
}

bool
tc_opt_value_capture(tc_t *tc, type_t subject, velo_ast_node_t *pat)
{
    if (!tc->opt_guard_ok || subject.kind != TY_OPTIONAL ||
        !opt_value_pattern(pat) ||
        (!opt_value_subject(subject) && !velo_ast_pattern_is_none(pat))) {
        return false;
    }
    if (tc->quiet) {
        /* The provisional pass types the literals and binds nothing. */
        if (pat->aux == VELO_AST_PAT_LITERAL) {
            (void)check_expr(tc, pat->a);
        }
        for (size_t i = 0; i < pat->items.count && !tc->failed; i++) {
            (void)check_expr(tc, pat->items.items[i]->a);
        }
        return true;
    }
    /* The guard's `==` is not one the reader wrote: a literal of another
     * kind is refused here, in pattern words. */
    size_t n = pat->aux == VELO_AST_PAT_LITERAL ? 1 : pat->items.count;
    for (size_t i = 0; i < n && !tc->failed; i++) {
        const velo_ast_node_t *lit =
            pat->aux == VELO_AST_PAT_LITERAL ? pat->a : pat->items.items[i]->a;
        type_t lt = check_expr(tc, lit);
        if (!tc->failed && lt.kind != TY_NONE &&
            !assignable(lt, *subject.elem)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, lit,
                    "%s literal pattern can never match a `%s` value",
                    tc_a(tn(lt)), tn(subject));
        }
    }
    if (tc->failed) {
        return true;
    }
    opt_guard_add(tc, opt_value_capture(tc, pat));
    if (!tc->failed) {
        check_pattern(tc, subject, pat);
    }
    return true;
}

/* Is @p pat an or-pattern of literals with a `None` alternative? */
static bool
opt_or_none_pattern(const velo_ast_node_t *pat)
{
    if (pat == NULL || pat->aux != VELO_AST_PAT_OR || !opt_value_pattern(pat)) {
        return false;
    }
    for (size_t i = 0; i < pat->items.count; i++) {
        if (velo_ast_pattern_is_none(pat->items.items[i])) {
            return true;
        }
    }
    return false;
}

/* An unguarded `case None | <literal>...:` arm. */
static bool
opt_or_none_arm(const velo_ast_node_t *arm)
{
    return arm->b == NULL && opt_or_none_pattern(arm->a);
}

void
tc_opt_or_none_rewrite(tc_t *tc, type_t subject, velo_ast_node_t *arm,
                       bool proved)
{
    velo_ast_node_t *pat = arm->a;
    if (tc->quiet || !opt_value_subject(subject) || !opt_or_none_pattern(pat)) {
        return;
    }
    if (!proved) {
        /* A capture of the whole optional, which None reaches. */
        opt_guard_add(tc, opt_value_capture(tc, pat));
        return;
    }
    /* An earlier arm took None: the alternative can never match. */
    size_t kept = 0;
    for (size_t i = 0; i < pat->items.count; i++) {
        velo_ast_node_t *alt = pat->items.items[i];
        if (velo_ast_pattern_is_none(alt)) {
            velo_ast_free(alt);
        } else {
            pat->items.items[kept++] = alt;
        }
    }
    pat->items.count = kept;
    if (kept == 1) {
        velo_ast_node_t *only = pat->items.items[0];
        free((void *)pat->items.items);
        pat->items = (velo_ast_list_t){0};
        pat->aux = VELO_AST_PAT_LITERAL;
        pat->a = only->a;
        only->a = NULL;
        velo_ast_free(only);
    }
}

/* Is @p arm one opt_value_capture made of an unguarded `None | ...` arm: a
 * minted capture whose guard starts with its None test? */
static bool
opt_rewritten_takes_none(const velo_ast_node_t *arm)
{
    const velo_ast_node_t *pat = arm->a;
    if (pat == NULL || pat->aux != VELO_AST_PAT_CAPTURE || arm->b == NULL ||
        pat->text == NULL ||
        !velo_mangle_contains_sep(pat->text, pat->text_len)) {
        return false;
    }
    const velo_ast_node_t *g = arm->b;
    while (g->kind == VELO_AST_BINARY && g->op == VELO_TOK_KW_OR) {
        g = g->a;
    }
    return g->kind == VELO_AST_BINARY && g->op == VELO_TOK_EQ && g->a != NULL &&
           g->a->kind == VELO_AST_IDENT && g->a->text_len == pat->text_len &&
           memcmp(g->a->text, pat->text, pat->text_len) == 0 && g->b != NULL &&
           g->b->kind == VELO_AST_NONE;
}

static void check_or_pattern(tc_t *tc, type_t subject,
                             const velo_ast_node_t *pat);
static void check_or_alt(tc_t *tc, type_t subject, const velo_ast_node_t *alt,
                         bool nested);

/* Check a match pattern against the type it will be matched against, binding
 * any capture names into the (flat) scope. Recurses for struct sub-patterns. */
void
check_pattern(tc_t *tc, type_t subject, const velo_ast_node_t *pat)
{
    if (subject.kind == TY_OPTIONAL && pat->aux != VELO_AST_PAT_WILDCARD &&
        pat->aux != VELO_AST_PAT_CAPTURE) {
        if (tc_opt_value_capture(tc, subject, (velo_ast_node_t *)pat)) {
            return;
        }
        /* an optional FIELD's sub-pattern: a capture, `_` or a value */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                "a pattern on `%s` is a literal or None outside an error "
                "arm and an or-pattern, else capture it (`case P(v):`)",
                tn(subject));
        return;
    }
    switch ((velo_ast_pat_kind_t)pat->aux) {
    case VELO_AST_PAT_WILDCARD:
        return;
    case VELO_AST_PAT_REFINE:
    case VELO_AST_PAT_CAPTURE: {
        type_t vt;
        if (pattern_is_refine(pat) && pattern_names_struct(tc, pat, &vt)) {
            if (tc->quiet) {
                /* The provisional pass binds the name and leaves the
                 * tree alone: its subject may not be resolved yet. */
                sym_define_at(tc, pat, pat->text, pat->text_len, vt, false,
                              false);
                return;
            }
            variant_pattern_rewrite(tc, subject, (velo_ast_node_t *)pat);
            if (!tc->failed && pat->aux == VELO_AST_PAT_STRUCT) {
                check_pattern(tc, subject, pat); /* now a struct pattern */
            }
            return;
        }
        if (tc->failed) {
            return;
        }
    }
        /* A const name here reads as a COMPARISON and is not one: a bare name
         * in a pattern captures, so `case LIMIT:` would bind a fresh local
         * shadowing the const and match ANYTHING — silently, and identically on
         * both backends. It is the one place a const reference is not folded,
         * because a pattern's name never reaches the IDENT arm that folds.
         *
         * An enum has a dotted escape (`case Color.RED:` compares); a const has
         * no such form, so there is nothing to point the reader at yet. Reject
         * rather than let it read one way and mean the other. */
        /* ...and NOT of `<Type> as NAME`, whose binding is
         * explicit: there is no bare name to misread as a comparison, so the
         * argument above simply does not apply. Shadowing a const is legal for
         * an ordinary local (measured: `LIMIT: int = 3` beside `const LIMIT`
         * compiles and prints 3), and this form is that, not a bare capture. */
        if (!pattern_is_refine(pat) &&
            const_lookup(tc, pat->text, pat->text_len) != NULL) {
            /* Terse on purpose: a diagnostic is capped at 160 bytes, and the
             * suggestion at the end is the part a reader acts on — a longer
             * explanation would truncate exactly it away. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                    "'%.*s' is a const, and a pattern name CAPTURES rather "
                    "than compares (this matches anything). Use a guard: "
                    "`case v if v == %.*s:`",
                    (int)pat->text_len, pat->text, (int)pat->text_len,
                    pat->text);
            return;
        }
        if (!pattern_is_refine(pat) &&
            (capture_names_type(tc, pat) ||
             capture_names_member(tc, subject, pat))) {
            return;
        }
        {
            /* A REFINEMENT PATTERN (`case Pos as p:`) is a
             * capture whose BINDING TYPE is narrowed, and its predicate is
             * spliced onto the arm's guard by the MATCH arm below. Both halves
             * are decided HERE, in the one place that knows the rule. */
            type_t bound = subject;
            if (pattern_is_refine(pat)) {
                bound = refine_pattern_type(tc, subject, pat);
                if (tc->failed) {
                    return;
                }
            }
            /* a top-level capture of a fresh call OWNS it, frozen like an
             * immutable local (capture_owns_subject); any other capture
             * inherits its SUBJECT's root (a capture of a frozen value is
             * frozen; of a view into a `mut` root, not). Asked BEFORE the
             * define: a capture that shadows the subject's root (`match ys:
             * case ys:`) must not answer for it. A capture that rebinds a
             * `mut` local keeps it mutable (the define does), so it owns the
             * value as a `mut` binding: not frozen. */
            const sym_t *prev = sym_find(tc, pat->text, pat->text_len);
            bool mut_b = prev != NULL && prev->flow.mutable;
            tc_capture_root_t root = capture_subject_root(tc);
            if (root == TC_CAPTURE_OF_MUT && tc->match_subject_sum &&
                tc->match_depth == 0) {
                root = TC_CAPTURE_OF_MUT_SUM;
            }
            tc_frozen_t cf =
                capture_owns_subject(tc)
                    ? tc_bind_frozen(tc, tc->match_subject, bound, mut_b, pat)
                    : tc_expr_frozen_member(tc, tc->match_subject,
                                            tc->match_depth, bound);
            sym_define_at(tc, pat, pat->text, pat->text_len, bound, false,
                          false);
            {
                sym_t *cs = sym_find(tc, pat->text, pat->text_len);
                if (cs != NULL && !cs->flow.mutable) {
                    cs->capture = root;
                }
            }
            if (tc_type_freezable(bound)) {
                sym_set_frozen(tc, pat->text, pat->text_len, cf);
            }
            /* Record the capture's TYPE (the subject it is matched against —
             * the whole subject for a top-level capture, a field/element/value
             * type for a nested one; the REFINED type for a refinement
             * pattern, which records as its erased BASE and is exactly right)
             * on the pattern node, so the C backend types the capture local
             * correctly (native_local_type reads it) instead of defaulting it
             * to int64. */
            record_node_type(tc, pat, bound);
            /* THE FORM IS EXPANDED AWAY HERE, exactly like a meta node: a
             * refinement pattern binds identically to a capture at runtime
             * (the predicate rides the GUARD), so no backend ever sees
             * VELO_AST_PAT_REFINE and none of the ~33 sites that ask "is this
             * a capture?" has to learn a second answer. The type node stays on
             * `a` as the re-derivation source — see the kind's doc. */
            ((velo_ast_node_t *)pat)->aux = VELO_AST_PAT_CAPTURE;
        }
        return;
    case VELO_AST_PAT_LITERAL:
        /* A scalar / enum literal compared to the subject by `==`. Record the
         * SUBJECT's type on the pattern node (the literal keeps its own on
         * pat->a): the compiler picks a typed EQ when subject and literal share
         * a kind. velo permits a cross-kind literal pattern (`case 5:` on a str
         * subject); it can never match, so the compiler folds it to a
         * never-matching arm — no comparison, and no runtime tag, is emitted.
         */
        {
            type_t lt = check_expr(tc, pat->a);
            /* str and bytes never mix (docs/bytes-design.md §3),
             * and a literal pattern is a `==`: a str literal against a bytes
             * subject (or the reverse) is the mixing error, NOT a never-
             * matching arm — both are byte strings at run time, so the
             * cross-kind fold above would silently COMPARE them (measured:
             * `case "x":` on `b"x"` matched on both backends before this
             * arm). A bytes literal against a bytes subject is the ordinary
             * typed str-pattern path. */
            if (subject.kind != TY_ANY && lt.kind != TY_ANY &&
                (subject.kind == TY_BYTES) != (lt.kind == TY_BYTES)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                        "a literal pattern cannot mix %s and %s", tn(lt),
                        tn(subject));
                return;
            }
        }
        /* a scalar literal can never equal a container, array,
         * channel, range, handle or function value, and the VM has no EQ op
         * for one (the compiler's comparability classes cover only number /
         * string / reference, so the cross-kind fold above cannot apply) --
         * refuse it here, at the checker, rather than let the VM fault with
         * "no static type". An ALLOWLIST by omission: every kind the VM can
         * compare (scalars, str, bytes, enum, struct / sum / protocol / None
         * references) and a generic `T`, whose clone is checked per
         * instantiation, stay accepted. */
        if (subject.kind == TY_TUPLE || subject.kind == TY_LIST ||
            subject.kind == TY_DICT || subject.kind == TY_SET ||
            subject.kind == TY_ARRAY || subject.kind == TY_CHAN ||
            subject.kind == TY_RANGE || subject.kind == TY_FILE ||
            subject.kind == TY_SOCKET || subject.kind == TY_FUNC ||
            subject.kind == TY_FUTURE) {
            /* inside a monomorphized CLONE the subject is the
             * instantiation of a `T` the generic body is fine for other
             * instantiations of, so the arm is DEAD for this one, not an
             * error: it folds to a never-matching arm (compiler.c
             * pattern_never_matches; the native twin lowers it to `0`). */
            if (!tc->in_mono_clone) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                        "a literal pattern cannot match %s subject",
                        tc_a(tn(subject)));
                return;
            }
        }
        record_node_type(tc, pat, subject);
        return;
    case VELO_AST_PAT_STRUCT: {
        /* A struct pattern matches a struct-represented value only. Reject a
         * subject that can never be one (mirroring the sequence/mapping
         * patterns below), so MATCH_TYPE only ever sees a struct/sum/protocol
         * value (a struct pointer or None) and reads no runtime tag. TY_ANY is
         * permissive but the value-expression gate already rejects an any-typed
         * subject. */
        if (subject.kind != TY_ANY && subject.kind != TY_STRUCT &&
            subject.kind != TY_SUM && subject.kind != TY_PROTOCOL) {
            tc_fail(
                tc, VELO_ERROR_LANG_TYPE, pat,
                "a struct pattern matches a struct, sum, or protocol, not %s",
                tn(subject));
            return;
        }
        /* A dotted struct pattern `mod.Name(…)` (a sum variant from an imported
         * module) resolves by module id, like a dotted type; a bare name by
         * scope. */
        const velo_ast_node_t *sdecl = NULL;
        if (pat->a != NULL) {
            int pmod = module_lookup(tc, pat->a->text, pat->a->text_len);
            if (pmod < 0) {
                tc_fail(tc, VELO_ERROR_LANG_NAME, pat,
                        "unknown module '%.*s' — did you `import` it?",
                        (int)pat->a->text_len, pat->a->text);
                return;
            }
            if (velo_ast_name_is_private(pat->text, pat->text_len) &&
                !velo_ast_private_reaches(tc->program, (uint16_t)pmod,
                                          tc->cur_mod)) {
                tc_fail(tc, VELO_ERROR_LANG_NAME, pat,
                        "'%.*s' is private to module '%.*s'",
                        (int)pat->text_len, pat->text, (int)pat->a->text_len,
                        pat->a->text);
                return;
            }
            sdecl = module_member_struct(tc, pmod, pat->text, pat->text_len);
        } else {
            sdecl = struct_lookup(tc, pat->text, pat->text_len);
        }
        if (sdecl == NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                    "unknown struct '%.*s' in a pattern", (int)pat->text_len,
                    pat->text);
            return;
        }
        /* A handle is a foreign pointer read through C member offsets, never
         * a velo struct object; its fields are read as `v.f`. */
        if (sdecl->flag) {
            if (sdecl->items.count == 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                        "a struct pattern cannot match the opaque '@extern' "
                        "handle '%.*s': capture it (`case h:`)",
                        (int)sdecl->text_len, sdecl->text);
            } else {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                        "a struct pattern cannot match the '@extern' handle "
                        "'%.*s': read its fields as `v.field`",
                        (int)sdecl->text_len, sdecl->text);
            }
            return;
        }
        /* record the resolved struct on the pattern itself —
         * codegen's pattern_struct_decl (the ONE place the gate and the
         * emitter agree which struct a pattern names) must not re-derive this
         * by a fresh by-name scan on every call despite the checker having
         * just resolved it above; same shape as
         * CALL/IDENT/ATTR. */
        bool pat_generic = velo_ast_decl_is_generic(sdecl);
        if (pat_generic) {
            /* a generic's pattern matches the subject's clone
             * (or instance) -- and is renamed to that clone post-fixpoint. */
            sdecl = resolve_struct_pattern(tc, pat, sdecl, &subject);
            pat_generic = velo_ast_decl_is_generic(sdecl);
        }
        record_resolved_decl(tc, pat, sdecl);
        /* the type this pattern is matched against -- for a NESTED
         * pattern the field's type with the enclosing struct's instance
         * arguments substituted -- so the C gate reads a field's real type
         * from the stamp (as a literal or capture sub-pattern already
         * carries), never by re-resolving the field annotation's type
         * variable by name (native_pat_fields_ok). */
        record_node_type(tc, pat, subject);
        /* against a CONCRETE struct subject, a pattern naming a
         * different struct can never match (a struct value carries no tag
         * to dispatch on; the VM's arm simply never fires) — a bug, so
         * reject it. A sum or protocol subject takes the variant /
         * satisfier rule below.
         * NOT inside a generic CLONE (in_mono_clone): a `match v:` over a `T`
         * is checked once per instantiation, and an arm dead for this one is
         * live for another — the C gate's sdecl-identity decline
         * (codegen_gate_stmt.c) still covers that case. A pattern naming a
         * GENERIC struct was resolved against the subject above (its clone,
         * or the generic itself for an instance), so the identity test
         * holds for it too. */
        if (subject.kind == TY_STRUCT && subject.sdecl != NULL &&
            subject.sdecl != sdecl && !tc->in_mono_clone) {
            int qlen = pat->a != NULL ? (int)pat->a->text_len : 0;
            tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                    "struct pattern '%.*s%s%.*s' can never match a value of "
                    "type %s",
                    qlen, pat->a != NULL ? pat->a->text : "",
                    pat->a != NULL ? "." : "", (int)pat->text_len, pat->text,
                    tn(subject));
            return;
        }
        /* The same at a SUM or PROTOCOL subject (a nested field's, or the
         * match's own): a struct that is not one of the sum's variants, or
         * does not satisfy the protocol, is never the value there. A pattern
         * naming a generic struct was resolved above and is not judged. */
        if (!tc->in_mono_clone && !pat_generic && subject.sdecl != NULL &&
            ((subject.kind == TY_SUM && !struct_in_sum(subject.sdecl, sdecl)) ||
             (subject.kind == TY_PROTOCOL &&
              !struct_satisfies_protocol(sdecl, subject.sdecl)))) {
            int qlen = pat->a != NULL ? (int)pat->a->text_len : 0;
            tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                    "struct pattern '%.*s%s%.*s' can never match a value of "
                    "%s %s",
                    qlen, pat->a != NULL ? pat->a->text : "",
                    pat->a != NULL ? "." : "", (int)pat->text_len, pat->text,
                    subject.kind == TY_SUM ? "sum type" : "protocol type",
                    tn(subject));
            return;
        }
        if (pat->items.count != sdecl->items.count) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                    "struct pattern '%.*s' expects %zu field(s), got %zu",
                    (int)pat->text_len, pat->text, sdecl->items.count,
                    pat->items.count);
            return;
        }
        /* a field's type is resolved with the struct's type
         * params in scope, then substituted with the SUBJECT's instance
         * arguments when the subject is this struct (a `Box[int]` subject's
         * `v: T` field binds an int) -- the field-access rule
         * (check_expr_attr). A pattern naming a generic struct with no such
         * instance (a sum or protocol subject) gets no type-param scope, so
         * its field check still fails ("unknown type 'T'"). */
        const velo_ast_node_t *saved_scope = tc->tparam_scope;
        tvar_binding_t *b = NULL;
        int nb = 0;
        if (pat_generic && subject.kind == TY_STRUCT &&
            subject.sdecl == sdecl) {
            tc->tparam_scope = sdecl->c;
            /* tc's binding-scratch pool, popped below. */
            b = tc_bindings_push(tc);
            if (b == NULL) {
                tc->tparam_scope = saved_scope;
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, pat, "out of memory");
                return;
            }
            nb = struct_instance_bindings(&subject, b);
        }
        for (size_t i = 0; i < sdecl->items.count && !tc->failed; i++) {
            /* A sub-pattern other than `_` reads its field: a `_`-private
             * one only where tc_field_reachable says so. */
            const velo_ast_node_t *fd = sdecl->items.items[i];
            const velo_ast_node_t *sub = pat->items.items[i];
            if (sub->aux != VELO_AST_PAT_WILDCARD &&
                !tc_field_reachable(tc, sub, sdecl, fd->text, fd->text_len)) {
                break;
            }
            type_t ft = tc_field_type(tc, sdecl->items.items[i]);
            if (nb > 0) {
                ft = subst(tc, ft, b, nb);
            }
            tc->match_depth++; /* a nested capture */
            check_pattern(tc, ft, pat->items.items[i]);
            tc->match_depth--;
        }
        if (b != NULL) {
            tc_bindings_pop(tc);
        }
        tc->tparam_scope = saved_scope;
        if (pat->b != NULL && !tc->failed) {
            /* A variant pattern's binding (variant_pattern_rewrite): the
             * matched object itself, at the variant's type. */
            if (subject.kind != TY_SUM && subject.kind != TY_PROTOCOL &&
                !tc->in_mono_clone &&
                !(subject.kind == TY_STRUCT && subject.sdecl == sdecl &&
                  tc->err_variant_arm && tc->match_depth == 0)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                        "`%.*s as <name>` tests a variant of a sum or protocol "
                        "subject, "
                        "and this one is %s",
                        (int)pat->text_len, pat->text, tn(subject));
                return;
            }
            check_pattern(tc, struct_type(sdecl), pat->b);
        }
        return;
    }
    case VELO_AST_PAT_OR:
        check_or_pattern(tc, subject, pat);
        return;
    case VELO_AST_PAT_SEQUENCE: {
        /* `[p0, p1, …]` matches a list/tuple of exactly that many elements;
         * each sub-pattern is checked against the element type. */
        if (subject.kind != TY_ANY && subject.kind != TY_LIST &&
            subject.kind != TY_TUPLE) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                    "a sequence pattern matches a list or tuple, not %s",
                    tn(subject));
            return;
        }
        if (subject.kind == TY_TUPLE && subject.elems != NULL) {
            /* The sub-pattern's own type is the position's: the
             * native gate reads it to admit a NESTED tuple position or a
             * tuple-valued struct field, as it reads a literal's stamp. */
            record_node_type(tc, pat, subject);
            /* Fixed arity: the pattern's length must equal the tuple's (it
             * could never match otherwise), and each sub-pattern gets its
             * POSITION's type — a heterogeneous tuple destructures naturally.
             */
            if (pat->items.count != subject.nelems) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                        "a sequence pattern of %zu elements can never match "
                        "%s (arity %u)",
                        pat->items.count, tn(subject), subject.nelems);
                return;
            }
            for (size_t i = 0; i < pat->items.count && !tc->failed; i++) {
                tc->match_depth++; /* a nested capture */
                check_pattern(tc, deref_or_any(subject.elems[i]),
                              pat->items.items[i]);
                tc->match_depth--;
            }
            return;
        }
        if (subject.kind == TY_LIST) {
            /* Stamped like a tuple subject's sequence: the gate reads it to
             * admit a nested sequence at a List element or a List-typed
             * tuple position. */
            record_node_type(tc, pat, subject);
        }
        type_t elem = (subject.kind == TY_LIST || subject.kind == TY_TUPLE)
                          ? deref_or_any(subject.elem)
                          : scalar(TY_ANY);
        for (size_t i = 0; i < pat->items.count && !tc->failed; i++) {
            tc->match_depth++; /* a nested capture */
            check_pattern(tc, elem, pat->items.items[i]);
            tc->match_depth--;
        }
        return;
    }
    case VELO_AST_PAT_MAPPING: {
        /* `{k0: p0, …}` matches a dict containing each key; the key is compared
         * by `==` and each value sub-pattern is checked against the value type.
         * items = alternating key expr, value pattern. */
        if (subject.kind != TY_ANY && subject.kind != TY_DICT) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                    "a mapping pattern matches a dict, not %s", tn(subject));
            return;
        }
        type_t val = subject.kind == TY_DICT ? deref_or_any(subject.elem)
                                             : scalar(TY_ANY);
        for (size_t i = 0; i + 1 < pat->items.count && !tc->failed; i += 2) {
            type_t kt = check_expr(tc, pat->items.items[i]); /* the key */
            if (subject.kind == TY_DICT && subject.key != NULL &&
                !assignable(kt, deref_or_any(subject.key))) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, pat->items.items[i],
                        "a mapping key of type %s cannot match a dict keyed by "
                        "%s",
                        tn(kt), tn(deref_or_any(subject.key)));
            }
            tc->match_depth++; /* a nested capture */
            check_pattern(tc, val, pat->items.items[i + 1]);
            tc->match_depth--;
        }
        return;
    }
    }
}

/* One name an or-pattern alternative binds: its first capture node in the
 * alternative and the type the check bound it at. */
typedef struct {
    const velo_ast_node_t *cap;
    type_t ty;
} or_bind_t;

/* The most names one or-pattern alternative may bind. */
#define OR_BIND_MAX 32

/* Append each name @p pat binds to @p out (@p *n entries of @p cap), once
 * per name, typed by its binding in the symbol table (just made by the
 * alternative's check). False when there are more than @p cap names. A
 * mapping's items alternate key expressions and value patterns. */
static bool
collect_or_binds(tc_t *tc, const velo_ast_node_t *pat, or_bind_t *out,
                 size_t cap, size_t *n)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return true;
    }
    if (pat->aux == VELO_AST_PAT_CAPTURE) {
        for (size_t i = 0; i < *n; i++) {
            if (out[i].cap->text_len == pat->text_len &&
                memcmp(out[i].cap->text, pat->text, pat->text_len) == 0) {
                return true;
            }
        }
        if (*n == cap) {
            return false;
        }
        sym_t *sym = sym_find(tc, pat->text, pat->text_len);
        out[*n].cap = pat;
        out[*n].ty = sym != NULL ? sym->flow.ty : scalar(TY_ANY);
        (*n)++;
        return true;
    }
    for (size_t i = 0; i < pat->items.count; i++) {
        if (!collect_or_binds(tc, pat->items.items[i], out, cap, n)) {
            return false;
        }
    }
    return true;
}

/* The index of the name @p cap spells in @p binds, or -1. */
static int
or_bind_find(const or_bind_t *binds, size_t n, const velo_ast_node_t *cap)
{
    for (size_t i = 0; i < n; i++) {
        if (binds[i].cap->text_len == cap->text_len &&
            memcmp(binds[i].cap->text, cap->text, cap->text_len) == 0) {
            return (int)i;
        }
    }
    return -1;
}

/* An or-pattern: each alternative checked (check_or_alt), and every
 * alternative binds the SAME names, each at the SAME type as in the first
 * alternative (no join to a wider type). Each alternative stores its own
 * captures into the one binding per name, so whichever alternative matched
 * leaves every name bound. A refinement pattern is refused in an
 * alternative (its predicate would have to become a guard of one
 * alternative only). @p first and @p here hold OR_BIND_MAX names each. */
static void
check_or_alts(tc_t *tc, type_t subject, const velo_ast_node_t *pat,
              or_bind_t *first, or_bind_t *here)
{
    size_t nfirst = 0;
    for (size_t i = 0; i < pat->items.count && !tc->failed; i++) {
        const velo_ast_node_t *alt = pat->items.items[i];
        if (pattern_has_refine(alt)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, alt,
                    "an or-pattern alternative cannot hold an `as` pattern "
                    "(a refinement or a variant); write separate cases");
            return;
        }
        check_or_alt(tc, subject, alt, false);
        if (tc->failed) {
            return;
        }
        or_bind_t *binds = i == 0 ? first : here;
        size_t nb = 0;
        if (!collect_or_binds(tc, alt, binds, OR_BIND_MAX, &nb)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, alt,
                    "an or-pattern alternative binds more than %d names",
                    OR_BIND_MAX);
            return;
        }
        if (i == 0) {
            nfirst = nb;
            continue;
        }
        for (size_t k = 0; k < nfirst; k++) {
            int j = or_bind_find(here, nb, first[k].cap);
            const velo_ast_node_t *c = first[k].cap;
            if (j < 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, alt,
                        "this or-pattern alternative does not bind '%.*s', "
                        "which the first alternative binds; every "
                        "alternative binds the same names",
                        (int)c->text_len, c->text);
                return;
            }
            if (!inst_type_same_refined(&first[k].ty, &here[j].ty)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, here[j].cap,
                        "'%.*s' is %s in the first or-pattern alternative "
                        "but %s in this one; an or-pattern binds each name "
                        "at one type",
                        (int)c->text_len, c->text, tn(first[k].ty),
                        tn(here[j].ty));
                return;
            }
        }
        for (size_t j = 0; j < nb; j++) {
            if (or_bind_find(first, nfirst, here[j].cap) < 0) {
                const velo_ast_node_t *c = here[j].cap;
                tc_fail(tc, VELO_ERROR_LANG_TYPE, c,
                        "this or-pattern alternative binds '%.*s', which the "
                        "first alternative does not; every alternative "
                        "binds the same names",
                        (int)c->text_len, c->text);
                return;
            }
        }
    }
}

/* check_or_alts with its two name tables on the heap: an or-pattern nests
 * (an alternative's field or tuple position may hold another), so the tables
 * stay out of a frame the recursion repeats. */
static void
check_or_pattern(tc_t *tc, type_t subject, const velo_ast_node_t *pat)
{
    or_bind_t *tables =
        (or_bind_t *)calloc((size_t)2 * OR_BIND_MAX, sizeof *tables);
    if (tables == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, pat, "out of memory");
        return;
    }
    /* An alternative's guard would hold for the whole arm. */
    bool guard_ok = tc->opt_guard_ok;
    tc->opt_guard_ok = false;
    check_or_alts(tc, subject, pat, tables, tables + OR_BIND_MAX);
    tc->opt_guard_ok = guard_ok;
    free(tables);
}

/* One alternative of an or-pattern (check_or_pattern compares the names the
 * alternatives bind): a literal; a struct pattern (checked by the
 * ordinary struct rule, so a struct no value of the subject's type can be is
 * refused per alternative, and left to the clone's fold in generic code); or,
 * over a TUPLE subject, a tuple pattern whose elements are literals, `_`
 * wildcards, captures, struct patterns, or nested such tuples. The arm
 * matches when any alternative matches (both backends OR the existing
 * literal / struct / tuple tests per alternative, and bind from the one that
 * matched).
 *
 * @p nested is true for an ELEMENT of a tuple alternative. There a literal must
 * be of the position's own type (a mismatch is an error, not the silent
 * never-matching fold a bare top-level cross-kind literal gets), because the
 * native tuple test compares a typed member and a numeric cross-kind (`1`
 * against a float position) would compare the wrong bits; `_` is allowed only
 * there (`case 1 | _` is just `case _`), and so is a capture: a bare name as
 * a whole alternative matches anything, so it would shadow the alternatives
 * after it.
 *
 * Every other shape (a mapping, list-sequence or nested or-pattern
 * alternative) is refused with the rule spelled out. */
static void
check_or_alt(tc_t *tc, type_t subject, const velo_ast_node_t *alt, bool nested)
{
    switch ((velo_ast_pat_kind_t)alt->aux) {
    case VELO_AST_PAT_LITERAL: {
        if (!nested && subject.kind == TY_TUPLE) {
            break; /* a bare literal never matches a tuple (VM would fault) */
        }
        check_pattern(tc, subject, alt);
        if (!nested || tc->failed || subject.kind == TY_ANY) {
            return;
        }
        type_t lt = check_expr(tc, alt->a);
        /* The position's BASE type: a refinement keeps its base kind, and
         * `None` fits a nullable (struct / sum / protocol) position, exactly
         * as in the ordinary tuple pattern. */
        type_t base = subject;
        base.refine = NULL;
        bool none_ok = lt.kind == TY_NONE &&
                       (subject.kind == TY_STRUCT || subject.kind == TY_SUM ||
                        subject.kind == TY_PROTOCOL);
        if (!tc->failed && lt.kind != TY_ANY && !none_ok &&
            (lt.kind != base.kind || !assignable(lt, base))) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, alt,
                    "a tuple alternative's literal of type %s cannot match a "
                    "position of type %s",
                    tn(lt), tn(subject));
        }
        return;
    }
    case VELO_AST_PAT_WILDCARD:
        if (nested) {
            return;
        }
        break;
    case VELO_AST_PAT_CAPTURE:
        if (nested) {
            check_pattern(tc, subject, alt); /* a tuple alternative's element */
            return;
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, alt,
                "an or-pattern alternative cannot be a bare name (it matches "
                "anything); write separate cases");
        return;
    case VELO_AST_PAT_REFINE:
        /* check_or_alts refused it (pattern_has_refine). */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, alt,
                "an or-pattern alternative cannot hold an `as` pattern "
                "(a refinement or a variant); write separate cases");
        return;
    case VELO_AST_PAT_SEQUENCE:
        if (subject.kind != TY_TUPLE || subject.elems == NULL) {
            if (subject.kind == TY_ANY) {
                return; /* an earlier error poisoned the subject */
            }
            break;
        }
        record_node_type(tc, alt, subject);
        if (alt->items.count != subject.nelems) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, alt,
                    "a sequence pattern of %zu elements can never match %s "
                    "(arity %u)",
                    alt->items.count, tn(subject), subject.nelems);
            return;
        }
        for (size_t i = 0; i < alt->items.count && !tc->failed; i++) {
            tc->match_depth++; /* a nested capture */
            check_or_alt(tc, deref_or_any(subject.elems[i]),
                         alt->items.items[i], true);
            tc->match_depth--;
        }
        return;
    case VELO_AST_PAT_STRUCT:
        check_pattern(tc, subject, alt);
        return;
    case VELO_AST_PAT_MAPPING:
    case VELO_AST_PAT_OR:
        break;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, alt,
            "an or-pattern alternative must be a literal, a struct pattern "
            "or, over a tuple, a tuple of literals, captures, struct patterns "
            "and `_`; write separate cases");
}

/* Is @p pat a refinement-free tuple pattern taking every value of @p t?
 * For an or-pattern, its first such tuple alternative, else NULL; for any
 * other pattern @p pat itself when it is one, else NULL. */
static const velo_ast_node_t *
irrefutable_tuple(type_t t, const velo_ast_node_t *pat)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return NULL;
    }
    if (pat->aux == VELO_AST_PAT_OR) {
        for (size_t i = 0; i < pat->items.count; i++) {
            const velo_ast_node_t *alt = pat->items.items[i];
            if (alt != NULL && alt->kind == VELO_AST_PATTERN &&
                alt->aux == VELO_AST_PAT_SEQUENCE &&
                irrefutable_tuple(t, alt) != NULL) {
                return alt;
            }
        }
        return NULL;
    }
    return pat->aux == VELO_AST_PAT_SEQUENCE && !pattern_has_refine(pat) &&
                   pattern_irrefutable_for(t, pat)
               ? pat
               : NULL;
}

/* A bare capture in @p pat (matched against @p t) misread as a type or an
 * enum member, at the top or at a position of a tuple pattern: refused with
 * its hint. True when it failed the check. */
static bool
capture_misreads_name(tc_t *tc, type_t t, const velo_ast_node_t *pat)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN ||
        pattern_is_refine(pat)) {
        return false;
    }
    if (pat->aux == VELO_AST_PAT_CAPTURE) {
        return capture_names_type(tc, pat) || capture_names_member(tc, t, pat);
    }
    if (pat->aux != VELO_AST_PAT_SEQUENCE || t.kind != TY_TUPLE ||
        t.elems == NULL || pat->items.count != t.nelems) {
        return false;
    }
    for (size_t i = 0; i < pat->items.count; i++) {
        if (capture_misreads_name(tc, deref_or_any(t.elems[i]),
                                  pat->items.items[i])) {
            return true;
        }
    }
    return false;
}

bool
tc_refuse_early_irrefutable_arm(tc_t *tc, const velo_ast_node_t *match,
                                type_t subj, const bool *err_arm, bool or_pass)
{
    size_t n = match->items.count;
    /* Over a fallible subject a tuple pattern meets only the ok half. */
    type_t tup_subj = subj.kind == TY_ERRUNION ? deref_or_any(subj.elem) : subj;
    /* A type name read as a capture is the likelier misreading: said first,
     * for every arm. */
    for (size_t i = 0; i < n && !or_pass; i++) {
        const velo_ast_node_t *arm = match->items.items[i];
        const velo_ast_node_t *pat = arm != NULL ? arm->a : NULL;
        if (arm != NULL && arm->kind == VELO_AST_MATCH_CASE &&
            capture_misreads_name(tc, tup_subj, pat)) {
            return true;
        }
    }
    for (size_t i = 0; i < n; i++) {
        const velo_ast_node_t *arm = match->items.items[i];
        const velo_ast_node_t *pat = arm != NULL ? arm->a : NULL;
        if (arm == NULL || arm->kind != VELO_AST_MATCH_CASE || pat == NULL ||
            pat->kind != VELO_AST_PATTERN || pattern_is_refine(pat) ||
            arm->b != NULL) {
            continue; /* a guarded arm can fail */
        }
        /* A struct pattern is never irrefutable: a struct-typed value may
         * be None. An or-pattern waits for the second pass. */
        bool is_or = pat->aux == VELO_AST_PAT_OR;
        const velo_ast_node_t *whole = irrefutable_tuple(tup_subj, pat);
        bool bare = pat->aux == VELO_AST_PAT_WILDCARD ||
                    pat->aux == VELO_AST_PAT_CAPTURE;
        if (or_pass ? !is_or || whole == NULL
                    : is_or || (whole == NULL && !bare)) {
            continue;
        }
        bool later = false; /* a later arm this one hides */
        for (size_t j = i + 1; j < n && !later; j++) {
            later = err_arm == NULL || !err_arm[j];
        }
        if (!later) {
            continue;
        }
        if (pat->aux == VELO_AST_PAT_WILDCARD) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                    "`case _:` matches every value, so the arms after it "
                    "never run; make it the last arm");
        } else if (is_or) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, whole,
                    "this alternative of the or-pattern matches every value, "
                    "so the arms after it never run; make it the last arm");
        } else if (whole != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                    "this tuple pattern matches every value, so the arms "
                    "after it never run; make it the last arm");
        } else {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, pat,
                    "`case %.*s:` captures every value, so the arms after it "
                    "never run; make it the last arm",
                    (int)pat->text_len, pat->text);
        }
        return true;
    }
    return false;
}

bool
tc_optional_arm_unwraps(const velo_ast_node_t *pat, bool proved)
{
    if (pat == NULL || velo_ast_pattern_is_none(pat) ||
        pat->aux == VELO_AST_PAT_WILDCARD) {
        return false;
    }
    if (pat->aux == VELO_AST_PAT_CAPTURE && !pattern_is_refine(pat)) {
        return proved;
    }
    if (opt_or_none_pattern(pat)) {
        /* What the arm is once tc_opt_or_none_rewrite made it a capture, so
         * the provisional pass, which does not rewrite, answers the same. */
        return proved;
    }
    return true;
}

bool
tc_match_arm_takes_none(const velo_ast_node_t *arm)
{
    if (arm == NULL || arm->kind != VELO_AST_MATCH_CASE) {
        return false;
    }
    /* `case None | 0:` takes None as written and once rewritten
     * (opt_value_capture), so a first check and a re-check agree. */
    return (arm->b == NULL && velo_ast_pattern_is_none(arm->a)) ||
           opt_or_none_arm(arm) || opt_rewritten_takes_none(arm);
}

void
check_optional_arm_pattern(tc_t *tc, type_t subject, const velo_ast_node_t *pat,
                           bool proved)
{
    velo_ast_node_t *p = (velo_ast_node_t *)pat;
    p->unwraps_optional = false;
    if (velo_ast_pattern_is_none(pat)) {
        check_expr(tc, pat->a);
        record_node_type(tc, pat, subject);
        return;
    }
    if (!tc_optional_arm_unwraps(pat, proved)) {
        check_pattern(tc, subject, pat); /* `_`, or the whole optional */
        return;
    }
    if (tc->quiet && opt_or_none_pattern(pat) && opt_value_subject(subject)) {
        /* tc_opt_or_none_rewrite's shape, which only the real pass makes. */
        for (size_t i = 0; i < pat->items.count && !tc->failed; i++) {
            (void)check_expr(tc, pat->items.items[i]->a);
        }
        return;
    }
    if (pat->aux == VELO_AST_PAT_OR) {
        for (size_t i = 0; i < pat->items.count; i++) {
            if (velo_ast_pattern_is_none(pat->items.items[i])) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, pat->items.items[i],
                        "`None` cannot be one alternative of an or-pattern "
                        "over `%s`: give it its own `case None:` arm",
                        tn(subject));
                return;
            }
        }
    }
    check_pattern(tc, deref_or_any(subject.elem), pat);
    p->unwraps_optional = true;
}
