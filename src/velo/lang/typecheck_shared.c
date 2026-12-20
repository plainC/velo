/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_shared.c
 * @brief `shared Dict[K, V]` / `shared Set[T]` / `shared List[T]` in the
 *        checker
 *        (docs/shared-collections-surface.md §2,
 *        docs/shared-collections-values.md §5; the qualifier: DEC-68-24,
 *        DEC-68-29 in docs/shared-collections-design.md).
 *
 * A shared collection is a HANDLE: its operations act on the one collection
 * every holder sees, so none of them mutates the binding (as a `send` on a
 * Chan does not), and no `mut` root is asked for. Keys are int-like (int,
 * enum, char, bool), str or bytes; values are scalars (int, float, bool,
 * enum, char), str or bytes; every other shape is refused here, naming the
 * feature.
 */

#include "velo/lang/typecheck_shared.h"

#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/set_bulk.h"     /* the Set algebra methods */
#include "velo/lang/shared_lower.h" /* velo_lang_shared_same_path */
#include "velo/lang/token.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_served.h"

type_t
shared_dict_of(const type_t *key, const type_t *val)
{
    return (type_t){.kind = TY_SHARED_DICT, .elem = val, .key = key};
}

type_t
shared_set_of(const type_t *elem)
{
    return (type_t){.kind = TY_SHARED_SET, .elem = elem};
}

type_t
shared_list_of(const type_t *elem)
{
    return (type_t){.kind = TY_SHARED_LIST, .elem = elem};
}

bool
tc_kind_is_shared(ty_kind_t k)
{
    return tc_kind_is_shared_keyed(k) || k == TY_SHARED_LIST;
}

bool
tc_kind_is_shared_keyed(ty_kind_t k)
{
    return k == TY_SHARED_DICT || k == TY_SHARED_SET;
}

/* A key / set element: the Dict-key rule first (one predicate for Dict and
 * shared Dict, §5.1), then the kinds the runtime holds: int-like keys on the
 * path, str and bytes hashed (velo_lang_shared_keys_of). */
bool
tc_shared_key_ok(tc_t *tc, type_t k, const velo_ast_node_t *at,
                 const char *what)
{
    if (!hashable_key_ok(tc, k, at, what)) {
        return false;
    }
    switch (k.kind) {
    case TY_INT:
    case TY_ENUM:
    case TY_CHAR:
    case TY_BOOL:
    case TY_STRING:
    case TY_BYTES:
        return true;
    case TY_STRUCT:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a shared collection's %s must be int, enum, char, bool, str "
                "or bytes for now; a struct %s is not supported yet",
                what, what);
        return false;
    default:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a shared collection's %s must be int, enum, char, bool, str "
                "or bytes, not %s",
                what, tn(k));
        return false;
    }
}

/* A shared Dict value or a shared List element (@p coll, @p noun: "shared
 * Dict", "value") (§5.2): a scalar word, or a str / bytes the collection
 * holds a copy of. */
bool
tc_shared_value_ok(tc_t *tc, type_t v, const velo_ast_node_t *at,
                   const char *coll, const char *noun)
{
    switch (v.kind) {
    case TY_INT:
    case TY_FLOAT:
    case TY_BOOL:
    case TY_ENUM:
    case TY_CHAR:
    case TY_STRING:
    case TY_BYTES:
        return true;
    case TY_STRUCT:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "%s %ss must be int, float, bool, enum, char, str or bytes "
                "for now; a struct %s (%s) is not supported yet",
                coll, noun, noun, tn(v));
        return false;
    case TY_LIST:
    case TY_DICT:
    case TY_SET:
    case TY_TUPLE:
    case TY_ARRAY:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a container cannot be a %s %s (%s): every read would copy "
                "the whole of it",
                coll, noun, tn(v));
        return false;
    default:
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a %s %s must be int, float, bool, enum, char, str or bytes, "
                "not %s",
                coll, noun, tn(v));
        return false;
    }
}

/* DEC-68-29: one qualifier, a protocol per type. A row is a T that `shared`
 * admits and the protocol that makes it safe to reach from several tasks at
 * once; `shared` on any other T is refused, naming the rows. The planned
 * rows (a struct, List, Tensor / Array, the scalars) land with their slices.
 */
typedef enum shared_protocol {
    SHARED_PROTO_TRIE, /* the copy-on-write trie: one root, CAS commits */
} shared_protocol_t;

typedef struct shared_row {
    const char *name; /* T's spelling */
    uint32_t len;
    ty_kind_t kind; /* the type `shared T` checks to */
    shared_protocol_t protocol;
} shared_row_t;

static const shared_row_t g_shared_rows[] = {
    {"Dict", 4, TY_SHARED_DICT, SHARED_PROTO_TRIE},
    {"Set", 3, TY_SHARED_SET, SHARED_PROTO_TRIE},
    {"List", 4, TY_SHARED_LIST, SHARED_PROTO_TRIE},
};

#define SHARED_NROWS (sizeof g_shared_rows / sizeof g_shared_rows[0])

/* The row @p type_node (a `shared`-qualified TYPE) names, or NULL after a
 * refusal naming what IS admitted. */
static const shared_row_t *
shared_row_of(tc_t *tc, const velo_ast_node_t *type_node)
{
    if (type_node->a != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                "`shared` does not qualify a module-qualified type (%.*s.%.*s)",
                (int)type_node->a->text_len, type_node->a->text,
                (int)type_node->text_len, type_node->text);
        return NULL;
    }
    for (size_t i = 0; i < SHARED_NROWS; i++) {
        if (type_node->text_len == g_shared_rows[i].len &&
            memcmp(type_node->text, g_shared_rows[i].name,
                   g_shared_rows[i].len) == 0) {
            return &g_shared_rows[i];
        }
    }
    char admitted[64];
    size_t used = 0;
    admitted[0] = '\0';
    for (size_t i = 0; i < SHARED_NROWS && used < sizeof admitted; i++) {
        int w = snprintf(admitted + used, sizeof admitted - used, "%s%s",
                         i == 0                  ? ""
                         : i + 1 == SHARED_NROWS ? " and "
                                                 : ", ",
                         g_shared_rows[i].name);
        used += w > 0 ? (size_t)w : 0;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
            "`shared` qualifies %s for now, not %.*s", admitted,
            (int)type_node->text_len, type_node->text);
    return NULL;
}

/* The trie protocol's types: `shared Dict[K, V]` and `shared Set[T]`, keys
 * and values as shared_key_ok / shared_value_ok admit, and `shared
 * List[T]`, its index the path and T a value. */
static type_t
shared_trie_type(tc_t *tc, const velo_ast_node_t *type_node,
                 const shared_row_t *row)
{
    if (row->kind == TY_SHARED_LIST) {
        if (type_node->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                    "a shared List takes one element type (shared List[T])");
            return shared_list_of(NULL);
        }
        type_t et = ty_from_annotation(tc, type_node->items.items[0]);
        if (tc->failed ||
            !tc_shared_value_ok(tc, et, type_node, "shared List", "element")) {
            return shared_list_of(NULL);
        }
        return shared_list_of(elem_ptr(tc, et));
    }
    bool is_dict = row->kind == TY_SHARED_DICT;
    type_t none = is_dict ? shared_dict_of(NULL, NULL) : shared_set_of(NULL);
    if (type_node->items.count != (is_dict ? 2U : 1U)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                is_dict ? "a shared Dict takes a key and a value type "
                          "(shared Dict[K, V])"
                        : "a shared Set takes one element type (shared "
                          "Set[T])");
        return none;
    }
    type_t kt = ty_from_annotation(tc, type_node->items.items[0]);
    if (tc->failed ||
        !tc_shared_key_ok(tc, kt, type_node, is_dict ? "key" : "set element")) {
        return none;
    }
    if (!is_dict) {
        return shared_set_of(elem_ptr(tc, kt));
    }
    type_t vt = ty_from_annotation(tc, type_node->items.items[1]);
    if (tc->failed ||
        !tc_shared_value_ok(tc, vt, type_node, "shared Dict", "value")) {
        return none;
    }
    return shared_dict_of(elem_ptr(tc, kt), elem_ptr(tc, vt));
}

type_t
tc_shared_annotation(tc_t *tc, const velo_ast_node_t *type_node)
{
    const shared_row_t *row = shared_row_of(tc, type_node);
    if (row == NULL) {
        return scalar(TY_ANY);
    }
    switch (row->protocol) {
    case SHARED_PROTO_TRIE:
        return shared_trie_type(tc, type_node, row);
    }
    return scalar(TY_ANY);
}

/* The spellings DEC-68-24 replaced, refused with the one that replaced them
 * (@p s, @p n: a bare name; @p what: "" for an annotation, "()" for a call).
 */
static bool
shared_tombstone(tc_t *tc, const velo_ast_node_t *at, const char *s, uint32_t n,
                 const char *what)
{
    static const struct {
        const char *old;
        const char *now;
    } k_renamed[] = {
        {"SharedDict", "shared Dict[K, V]"},
        {"SharedSet", "shared Set[T]"},
        {"SharedList", "shared List[T]"},
    };
    for (size_t i = 0; i < sizeof k_renamed / sizeof k_renamed[0]; i++) {
        if (n == strlen(k_renamed[i].old) &&
            memcmp(s, k_renamed[i].old, n) == 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                    "`%s%s` was renamed: `shared` is a type qualifier, write "
                    "`%s%s` (docs/lang/naming.md)",
                    k_renamed[i].old, what, k_renamed[i].now, what);
            return true;
        }
    }
    return false;
}

bool
tc_shared_tombstone(tc_t *tc, const velo_ast_node_t *type_node, const char *s,
                    uint32_t n)
{
    /* A user type of the old name is that type, as a call's is. */
    return struct_lookup(tc, s, n) == NULL &&
           shared_tombstone(tc, type_node, s, n, "");
}

/* An empty `{}` (a DICT literal with no entries) in a shared Dict or Set
 * slot, or an empty `[]` in a shared List slot (@p kind), is the
 * target-typed construction (DEC-68-24 (1)); the recording check rewrites it
 * to the pinned call `shared()` both backends lower as a new handle. */
static bool
is_empty_literal(const velo_ast_node_t *node, ty_kind_t kind)
{
    return node != NULL &&
           node->kind ==
               (kind == TY_SHARED_LIST ? VELO_AST_LIST : VELO_AST_DICT) &&
           node->items.count == 0;
}

/* A bare `set()` (no task, struct or local of that name), the other empty
 * Set spelling; a shared Set slot takes it as it takes `{}`. */
static bool
is_bare_set_new(tc_t *tc, const velo_ast_node_t *node)
{
    return node != NULL && node->kind == VELO_AST_CALL &&
           node->items.count == 0 && node->a != NULL &&
           node->a->kind == VELO_AST_IDENT && !node->a->flag &&
           name_eq(node->a, "set") &&
           sig_lookup(tc, node->a->text, node->a->text_len) == NULL &&
           struct_lookup(tc, node->a->text, node->a->text_len) == NULL &&
           sym_find(tc, node->a->text, node->a->text_len) == NULL;
}

/* The rewritten `{}` / `set()`: a pinned `shared` callee, no arguments. */
static bool
is_pinned_shared_new(const velo_ast_node_t *node)
{
    return node != NULL && node->kind == VELO_AST_CALL &&
           node->items.count == 0 &&
           velo_ast_callee_is_pinned_builtin(node->a) &&
           name_eq(node->a, "shared");
}

bool
tc_shared_ctor_expected(tc_t *tc, const velo_ast_node_t *node, type_t expected,
                        type_t *out)
{
    if (!tc_kind_is_shared(expected.kind) || expected.elem == NULL ||
        (expected.kind == TY_SHARED_DICT && expected.key == NULL) ||
        !(is_empty_literal(node, expected.kind) || is_pinned_shared_new(node) ||
          (expected.kind == TY_SHARED_SET && is_bare_set_new(tc, node)))) {
        return false;
    }
    if (tc->in_default) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%s cannot be a default value; mint one and pass it in",
                tc_a(tn(expected)));
        *out = expected;
        return true;
    }
    if (!tc->quiet && node->kind == VELO_AST_CALL &&
        !is_pinned_shared_new(node)) { /* `set()`: its callee is renamed */
        velo_ast_node_t *callee = (velo_ast_node_t *)node->a;
        callee->text = "shared";
        callee->text_len = 6;
        velo_ast_pin_builtin_callee(callee);
    }
    if (!tc->quiet &&
        (node->kind == VELO_AST_DICT || node->kind == VELO_AST_LIST)) {
        velo_ast_node_t *callee =
            derive_named(VELO_AST_IDENT, node, "shared", 6);
        if (callee == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
            *out = scalar(TY_ANY);
            return true;
        }
        velo_ast_pin_builtin_callee(callee);
        velo_ast_node_t *call = (velo_ast_node_t *)node;
        call->kind = VELO_AST_CALL;
        call->a = callee;
    }
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SHARED_NEW);
    record_node_type(tc, node, expected);
    *out = expected;
    return true;
}

/* `shared Dict[K, V](d)`: a new shared dict holding a copy of Dict @p arg's
 * entries (the key and value types must be the annotation's, @p want). */
static type_t
shared_of(tc_t *tc, const velo_ast_node_t *node, const velo_ast_node_t *arg,
          type_t want)
{
    type_t plain = dict_of(want.key, want.elem);
    type_t d = check_expr_expected(tc, arg, plain);
    if (tc->failed) {
        return want;
    }
    if (d.kind != TY_DICT || !assignable(d, plain)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%s(d) copies a %s, got %s",
                tn(want), tn(plain), tn(d));
        return want;
    }
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SHARED_OF);
    return want;
}

/* `shared List[T](xs)` -> a new shared List holding a copy of plain List
 * @p arg's elements, in order (one commit). */
static type_t
shared_list_copy_in(tc_t *tc, const velo_ast_node_t *node,
                    const velo_ast_node_t *arg, type_t want)
{
    if (want.elem == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "internal: a shared List type without an element type");
        return want;
    }
    type_t plain = list_of(want.elem);
    type_t xs = check_expr_expected(tc, arg, plain);
    if (tc->failed) {
        return want;
    }
    if (tc_kind_is_shared(xs.kind)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%s(xs) from a %s is not supported yet (it reads every "
                "element)",
                tn(want), tn(xs));
        return want;
    }
    if (xs.kind != TY_LIST || !assignable(xs, plain)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%s(xs) copies a %s, got %s",
                tn(want), tn(plain), tn(xs));
        return want;
    }
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SHARED_OF);
    return want;
}

/* `shared T()` / `shared Dict[K, V](d)` / `shared List[T](xs)`: the explicit
 * construction, its callee the `shared`-qualified TYPE node the parser
 * built. */
static type_t
shared_explicit_ctor(tc_t *tc, const velo_ast_node_t *node)
{
    type_t t = ty_from_annotation(tc, node->a);
    if (tc->failed || !tc_kind_is_shared(t.kind)) {
        return scalar(TY_ANY);
    }
    if (tc->in_default) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "%s cannot be a default value; mint one and pass it in",
                tc_a(tn(t)));
        return t;
    }
    if (node->items.count == 0) {
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SHARED_NEW);
        return t;
    }
    bool one =
        node->items.count == 1 && node->items.items[0]->kind != VELO_AST_KWARG;
    if (t.kind == TY_SHARED_DICT && one) {
        return shared_of(tc, node, node->items.items[0], t);
    }
    if (t.kind == TY_SHARED_LIST && one) {
        return shared_list_copy_in(tc, node, node->items.items[0], t);
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
            t.kind == TY_SHARED_DICT   ? "%s() takes no argument, or one Dict "
                                         "to copy"
            : t.kind == TY_SHARED_LIST ? "%s() takes no argument, or one List "
                                         "to copy"
                                       : "%s() takes no arguments",
            tn(t));
    return t;
}

/* An IDENT callee naming @p name that no task, struct or local shadows. */
static bool
unshadowed_name(tc_t *tc, const velo_ast_node_t *callee, const char *name)
{
    return callee != NULL && callee->kind == VELO_AST_IDENT &&
           name_eq(callee, name) &&
           sig_lookup(tc, callee->text, callee->text_len) == NULL &&
           struct_lookup(tc, callee->text, callee->text_len) == NULL &&
           sym_find(tc, callee->text, callee->text_len) == NULL;
}

/* The free forms a method on a handle is rewritten to: `get(d, k, dflt)`,
 * `add(s, x)`, `remove(s, x)`, `append(xs, v)`, `extend(xs, ys)`, `pop(xs)`
 * (the call's flag marks the rewrite). */
static bool shared_snapshot_ok(tc_t *tc, const velo_ast_node_t *handle,
                               const velo_ast_node_t *at, const char *what);

/* `extend(xs, ys)` on a shared List @p h: ys a plain List of the element
 * type, appended as one run (one commit; in the block, deferred like its
 * appends). A shared ys is not read whole here. */
static bool
shared_list_extend(tc_t *tc, const velo_ast_node_t *node, type_t h, type_t *out)
{
    *out = scalar(TY_NONE);
    if (node->items.count != 2 || h.elem == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "extend() takes one list");
        return true;
    }
    type_t want = list_of(h.elem); /* the handle's own element type */
    type_t ys = check_expr_expected(tc, node->items.items[1], want);
    if (tc->failed) {
        return true;
    }
    if (tc_kind_is_shared(ys.kind)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "extend() from a %s is not supported yet (it reads every "
                "element)",
                tn(ys));
        return true;
    }
    if (ys.kind != TY_LIST) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "extend() takes a List, got %s (build one with a "
                "comprehension: [v for v in ...])",
                tn(ys));
        return true;
    }
    if (!assignable(ys, want)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "cannot extend %s with %s",
                tn(h), tn(ys));
        return true;
    }
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SHARED_BULK);
    return true;
}

/* A shared List's free form @p node (`append(xs, v)`, `pop(xs)`; the handle
 * @p h typed): its kind recorded and its type in @p *out. */
static bool
shared_list_free_form(tc_t *tc, const velo_ast_node_t *node, type_t h,
                      type_t *out)
{
    const velo_ast_node_t *callee = node->a;
    type_t elem = deref_or_any(h.elem);
    *out = scalar(TY_ANY);
    if (name_eq(callee, "pop")) {
        if (node->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "a shared List's pop() takes no index: it removes the "
                    "last element (removing from the middle would move "
                    "every later element)");
            return true;
        }
        if (tc->txn != NULL) {
            /* It reads the length (DEC-68-31); tc_shared_method already
             * refused another collection's. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "`pop` of a shared List inside its transaction block "
                    "reads the length; pop before or after the block");
            return true;
        }
        record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SHARED_POP);
        *out = elem;
        return true;
    }
    if (name_eq(callee, "extend")) {
        return shared_list_extend(tc, node, h, out);
    }
    if (name_eq(callee, "copy")) {
        if (node->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "copy() takes no arguments");
        } else if (shared_snapshot_ok(tc, node->items.items[0], node,
                                      "copy()")) {
            record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SHARED_COPY);
            *out = tc_shared_plain_twin(h);
        }
        return true;
    }
    if (!name_eq(callee, "append")) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "a shared List has no method '%.*s' (it has append, "
                "extend, pop and copy)",
                (int)callee->text_len, callee->text);
        return true;
    }
    if (node->items.count != 2) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "append() takes one element");
        return true;
    }
    type_t v = check_expr_expected(tc, node->items.items[1], elem);
    if (tc->failed) {
        return true;
    }
    if (!assignable(v, elem)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "append() on a %s expects %s, got %s", tn(h), tn(elem), tn(v));
        return true;
    }
    mark_widen(node->items.items[1], v, elem);
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SHARED_APPEND);
    *out = scalar(TY_NONE);
    return true;
}

static bool
shared_free_form(tc_t *tc, const velo_ast_node_t *node, type_t *out)
{
    const velo_ast_node_t *callee = node->a;
    if (!node->flag || callee == NULL || callee->kind != VELO_AST_IDENT ||
        node->items.count == 0 ||
        !(name_eq(callee, "get") || name_eq(callee, "setdefault") ||
          name_eq(callee, "add") || name_eq(callee, "remove") ||
          name_eq(callee, "copy") || name_eq(callee, "append") ||
          name_eq(callee, "extend") || name_eq(callee, "pop"))) {
        return false;
    }
    type_t h = check_expr(tc, node->items.items[0]);
    if (!tc_kind_is_shared(h.kind)) {
        tc_arm_checked_arg(tc, node->items.items[0], h);
        return false;
    }
    if (tc->failed) {
        *out = scalar(TY_ANY);
        return true;
    }
    if (h.kind == TY_SHARED_LIST) {
        return shared_list_free_form(tc, node, h, out);
    }
    if (name_eq(callee, "copy")) {
        *out = scalar(TY_ANY);
        if (node->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "copy() takes no arguments");
        } else if (shared_snapshot_ok(tc, node->items.items[0], node,
                                      "copy()")) {
            record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SHARED_COPY);
            *out = tc_shared_plain_twin(h);
        }
        return true;
    }
    bool is_setdefault = name_eq(callee, "setdefault");
    bool is_get = name_eq(callee, "get") || is_setdefault;
    size_t want = is_get ? 3 : 2;
    if (node->items.count != want) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                is_get ? "%.*s() takes a key and a default value"
                       : "%.*s() takes one element",
                (int)callee->text_len, callee->text);
        *out = scalar(TY_ANY);
        return true;
    }
    type_t key =
        h.kind == TY_SHARED_DICT ? deref_or_any(h.key) : deref_or_any(h.elem);
    type_t k = check_expr(tc, node->items.items[1]);
    if (!tc->failed && !assignable(k, key)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "%s expects %s, got %s",
                is_get ? "the key" : "the element", tn(key), tn(k));
    }
    if (is_get) {
        type_t v = deref_or_any(h.elem);
        type_t dv = check_expr_expected(tc, node->items.items[2], v);
        if (!tc->failed && !assignable(dv, v)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%.*s() default expects %s, got %s", (int)callee->text_len,
                    callee->text, tn(v), tn(dv));
        } else if (!tc->failed) {
            mark_widen(node->items.items[2], dv, v);
        }
        record_call_kind(tc, node,
                         is_setdefault ? VELO_AST_CALL_BUILTIN_SHARED_SETDEFAULT
                                       : VELO_AST_CALL_BUILTIN_SHARED_GET);
        *out = v;
        return true;
    }
    record_call_kind(tc, node,
                     name_eq(callee, "add")
                         ? VELO_AST_CALL_BUILTIN_SHARED_ADD
                         : VELO_AST_CALL_BUILTIN_SHARED_REMOVE);
    *out = scalar(TY_NONE);
    return true;
}

bool
tc_shared_call(tc_t *tc, const velo_ast_node_t *node, type_t *out)
{
    const velo_ast_node_t *callee = node->a;
    if (tc_served_call(tc, node, out)) {
        return true;
    }
    if (callee != NULL && callee->kind == VELO_AST_TYPE && callee->flag) {
        *out = shared_explicit_ctor(tc, node);
        return true;
    }
    if (is_pinned_shared_new(node)) {
        /* Reached only without the expected type that minted it. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "an empty shared collection takes its type from its slot");
        *out = scalar(TY_ANY);
        return true;
    }
    /* `SharedDict.of(d)`, `SharedDict()`, `SharedSet()`: the tombstones. */
    if (callee != NULL && callee->kind == VELO_AST_ATTR &&
        callee->text_len == 2 && memcmp(callee->text, "of", 2) == 0 &&
        unshadowed_name(tc, callee->a, "SharedDict")) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "`SharedDict.of(d)` was renamed: `shared` is a type "
                "qualifier, write `shared Dict[K, V](d)` "
                "(docs/lang/naming.md)");
        *out = scalar(TY_ANY);
        return true;
    }
    if (shared_free_form(tc, node, out)) {
        return true;
    }
    if (unshadowed_name(tc, callee, "SharedDict") ||
        unshadowed_name(tc, callee, "SharedSet") ||
        unshadowed_name(tc, callee, "SharedList")) {
        (void)shared_tombstone(tc, node, callee->text, callee->text_len, "()");
        *out = scalar(TY_ANY);
        return true;
    }
    return false;
}

/* A shared List index @p idx at @p at: inside the List's transaction block a
 * constant negative one is refused, since it reads the length (DEC-68-31; a
 * computed one faults there). False after a refusal. */
static bool
shared_list_txn_index_ok(tc_t *tc, const velo_ast_node_t *idx,
                         const velo_ast_node_t *at)
{
    int64_t v = 0;
    if (tc->txn == NULL || !const_int_index(idx, &v) || v >= 0) {
        return true;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
            "a negative index on a shared List inside its transaction block "
            "reads the length; index from the start, or read it before the "
            "block");
    return false;
}

type_t
tc_shared_index(tc_t *tc, const velo_ast_node_t *node, type_t base, type_t idx)
{
    if (base.kind == TY_SHARED_LIST) {
        if (!is_int_like(idx.kind)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "an index must be an integer, got %s", tn(idx));
            return scalar(TY_ANY);
        }
        if (tc_shared_txn_op(tc, node->a, node)) {
            (void)shared_list_txn_index_ok(tc, node->b, node);
        }
        return deref_or_any(base.elem);
    }
    if (base.kind == TY_SHARED_SET) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "a shared Set has no index; test membership with `x in s`");
        return scalar(TY_ANY);
    }
    type_t key = deref_or_any(base.key);
    if (!assignable(idx, key)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "shared Dict key expects %s, got %s", tn(key), tn(idx));
    }
    (void)tc_shared_txn_op(tc, node->a, node);
    return deref_or_any(base.elem);
}

/* Whether @p e reads the shared collection the IDENT @p h names (an index,
 * a `get` or a `len` -- their free forms, the handle at items[0] -- or an
 * `in`): the second operation of `d[k] = d[k] + 1`. */
static bool
reads_same_handle(const velo_ast_node_t *e, const velo_ast_node_t *h)
{
    if (e == NULL) {
        return false;
    }
    const velo_ast_node_t *base = NULL;
    if (e->kind == VELO_AST_INDEX) {
        base = e->a;
    } else if (e->kind == VELO_AST_CALL && e->items.count > 0 && e->a != NULL &&
               e->a->kind == VELO_AST_IDENT &&
               (name_eq(e->a, "get") || name_eq(e->a, "len"))) {
        base = e->items.items[0];
    } else if (e->kind == VELO_AST_BINARY && e->op == VELO_TOK_KW_IN) {
        base = e->b;
    }
    if (base != NULL && base->kind == VELO_AST_IDENT &&
        base->text_len == h->text_len &&
        memcmp(base->text, h->text, h->text_len) == 0) {
        return true;
    }
    if (reads_same_handle(e->a, h) || reads_same_handle(e->b, h) ||
        reads_same_handle(e->c, h)) {
        return true;
    }
    for (size_t i = 0; i < e->items.count; i++) {
        if (reads_same_handle(e->items.items[i], h)) {
            return true;
        }
    }
    return false;
}

/* `d[k] op= v` / `xs[i] op= v` outside a block: ONE atomic
 * read-modify-write (DEC-68-6), so only the operators
 * velo_lang_shared_update computes; @p list names a List's elements. */
static void
shared_aug_check(tc_t *tc, const velo_ast_node_t *stmt, type_t val, type_t rhs,
                 bool list)
{
    const char *coll = list ? "shared List" : "shared Dict";
    const char *unit = list ? "elements" : "values";
    if (val.kind != TY_INT && val.kind != TY_FLOAT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "an augmented assignment on a %s needs int or float %s, not "
                "%s",
                coll, unit, tn(val));
        return;
    }
    if (rhs.kind != TY_INT && rhs.kind != TY_FLOAT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "augmented assignment requires numbers");
        return;
    }
    if (val.kind == TY_INT && rhs.kind == TY_FLOAT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "cannot assign float to a %s of int %s", coll, unit);
        return;
    }
    if (val.kind == TY_INT && stmt->op == VELO_TOK_SLASHEQ) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "cannot assign float to a %s of int %s (`/` divides to a "
                "float; use `//=`)",
                coll, unit);
        return;
    }
    velo_token_kind_t binop = velo_token_augassign_binop(stmt->op);
    bool int_only = binop == VELO_TOK_PIPE || binop == VELO_TOK_AMP ||
                    binop == VELO_TOK_CARET || binop == VELO_TOK_SHL ||
                    binop == VELO_TOK_SHR;
    if (val.kind == TY_FLOAT && int_only) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "'%s' requires integer operands, got %s and %s",
                "bitwise operator", tn(val), tn(rhs));
        return;
    }
    mark_widen(stmt->b, rhs, val);
}

/* `xs[i] = v` / `xs[i] op= v` on a shared List @p xs: one commit that
 * replaces the element at i, never inserts (an index out of range faults as
 * List's does). */
static void
shared_list_assign(tc_t *tc, const velo_ast_node_t *stmt, type_t xs)
{
    const velo_ast_node_t *target = stmt->a;
    type_t elem = deref_or_any(xs.elem);
    type_t iv = check_expr(tc, target->b);
    type_t rhs = check_expr_expected(tc, stmt->b, elem);
    if (tc->failed || !tc_shared_txn_op(tc, target->a, stmt)) {
        return;
    }
    if (!is_int_like(iv.kind)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "an index must be an integer, got %s", tn(iv));
        return;
    }
    if (!shared_list_txn_index_ok(tc, target->b, stmt)) {
        return;
    }
    if (velo_token_is_augassign(stmt->op)) {
        record_node_type(tc, target, elem);
        shared_aug_check(tc, stmt, elem, rhs, true);
        return;
    }
    if (!assignable(rhs, elem)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "cannot assign %s to a shared List of %s", tn(rhs), tn(elem));
        return;
    }
    record_node_type(tc, target, elem);
    mark_widen(stmt->b, rhs, elem);
    if (tc->txn == NULL && target->a->kind == VELO_AST_IDENT &&
        reads_same_handle(stmt->b, target->a)) {
        tc_warning(tc, VELO_ERROR_LANG_TYPE, stmt, "%s",
                   TC_RMW_SHARED_LIST_MSG);
    }
}

void
tc_shared_assign(tc_t *tc, const velo_ast_node_t *stmt, type_t xs)
{
    const velo_ast_node_t *target = stmt->a;
    if (xs.kind == TY_SHARED_LIST) {
        shared_list_assign(tc, stmt, xs);
        return;
    }
    if (xs.kind == TY_SHARED_SET) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "a shared Set has no index to assign; add an element with "
                "s.add(x)");
        return;
    }
    type_t key = deref_or_any(xs.key);
    type_t val = deref_or_any(xs.elem);
    type_t iv = check_expr(tc, target->b);
    type_t rhs = check_expr_expected(tc, stmt->b, val);
    if (tc->failed || !tc_shared_txn_op(tc, target->a, stmt)) {
        return;
    }
    if (!assignable(iv, key)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "shared Dict key expects %s, got %s", tn(key), tn(iv));
        return;
    }
    record_node_type(tc, target, val);
    if (velo_token_is_augassign(stmt->op)) {
        shared_aug_check(tc, stmt, val, rhs, false);
        return;
    }
    if (!assignable(rhs, val)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "cannot assign %s to a shared Dict of %s values", tn(rhs),
                tn(val));
        return;
    }
    mark_widen(stmt->b, rhs, val);
    /* Inside a block the two reads are of one snapshot, validated at the
     * commit: correct, so no warning (§2.3). */
    if (tc->txn == NULL && target->a->kind == VELO_AST_IDENT &&
        reads_same_handle(stmt->b, target->a)) {
        tc_warning(tc, VELO_ERROR_LANG_TYPE, stmt, "%s", TC_RMW_SHARED_MSG);
    }
}

void
tc_shared_del(tc_t *tc, const velo_ast_node_t *stmt, type_t base)
{
    const velo_ast_node_t *target = stmt->a;
    if (base.kind == TY_SHARED_SET) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "cannot del from a shared Set: it removes an element with "
                "remove()");
        return;
    }
    if (base.kind == TY_SHARED_LIST) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "cannot del from a shared List: removing from the middle "
                "would move every later element; pop() removes the last");
        return;
    }
    type_t key = deref_or_any(base.key);
    type_t k = check_expr(tc, target->b);
    if (tc->failed || !tc_shared_txn_op(tc, target->a, stmt)) {
        return;
    }
    if (!assignable(k, key)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, stmt,
                "shared Dict key expects %s, got %s", tn(key), tn(k));
        return;
    }
    record_node_type(tc, target, deref_or_any(base.elem));
}

/* A method on a shared List: append, extend, pop and copy; a method that
 * moves elements (insert, remove) is refused by name. False after a
 * refusal. */
static bool
shared_list_method_ok(tc_t *tc, const velo_ast_node_t *node,
                      const velo_ast_node_t *callee)
{
    if (name_eq(callee, "append") || name_eq(callee, "extend") ||
        name_eq(callee, "pop") || name_eq(callee, "copy")) {
        return true;
    }
    if (name_eq(callee, "insert") || name_eq(callee, "remove")) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "a shared List has no %.*s(): inserting or removing in the "
                "middle would move every later element (it has append, "
                "extend, pop and copy)",
                (int)callee->text_len, callee->text);
    } else if (name_eq(callee, "transaction")) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "shared List.transaction() opens a block: `with "
                "xs.transaction():`");
    } else {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "a shared List has no method '%.*s' (it has append, "
                "extend, pop and copy)",
                (int)callee->text_len, callee->text);
    }
    return false;
}

/* The S1 method table: `get` on a dict, `add` / `remove` on a set. A method
 * a later slice adds is named with it; every other one is refused by name. */
type_t
tc_shared_method(tc_t *tc, const velo_ast_node_t *node,
                 const velo_ast_node_t *callee, type_t recv)
{
    if (recv.kind == TY_SHARED_LIST) {
        /* copy() names its own block refusal (shared_snapshot_ok). */
        if (!shared_list_method_ok(tc, node, callee) ||
            (!name_eq(callee, "copy") &&
             !tc_shared_txn_op(tc, callee->a, node))) {
            return scalar(TY_ANY);
        }
        if (tc->quiet) { /* the provisional pass must not splice */
            for (size_t i = 0; i < node->items.count; i++) {
                check_expr(tc, node->items.items[i]);
            }
            if (name_eq(callee, "copy")) {
                return tc_shared_plain_twin(recv);
            }
            return name_eq(callee, "pop") ? deref_or_any(recv.elem)
                                          : scalar(TY_NONE);
        }
        /* The receiver, checked once; the arming dies with this check. */
        const size_t mark = tc->narmed;
        if (!splice_method_receiver(tc, (velo_ast_node_t *)node, recv)) {
            tc->narmed = mark;
            return scalar(TY_ANY);
        }
        type_t r = check_call(tc, node); /* shared_list_free_form */
        tc->narmed = mark;
        return r;
    }
    bool dict = recv.kind == TY_SHARED_DICT;
    const char *tyname = dict ? "shared Dict" : "shared Set";
    /* The Set algebra and `update` ride their free forms
     * (typecheck_set_bulk.c), which refuse what reads every entry. */
    bool bulk =
        dict ? name_eq(callee, "update")
             : velo_lang_set_bulk_is_method(callee->text, callee->text_len);
    bool ok = bulk || name_eq(callee, "copy") ||
              (dict ? (name_eq(callee, "get") || name_eq(callee, "setdefault"))
                    : (name_eq(callee, "add") || name_eq(callee, "remove")));
    if (!ok) {
        const char *later = NULL;
        if (name_eq(callee, "transaction")) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%s.transaction() opens a block: `with d.transaction():`",
                    tyname);
            return scalar(TY_ANY);
        }
        if (name_eq(callee, "keys") || name_eq(callee, "values") ||
            name_eq(callee, "items")) {
            later = "iteration";
        }
        if (later != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%s.%.*s() is not supported yet (it needs %s)", tyname,
                    (int)callee->text_len, callee->text, later);
        } else {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                    "%s has no method '%.*s' (it has %s)", tyname,
                    (int)callee->text_len, callee->text,
                    dict ? "get, setdefault, update and copy"
                         : "add, remove, update and copy");
        }
        return scalar(TY_ANY);
    }
    /* A whole-collection read names its own block refusal. */
    int bulk_op = 0;
    bool reads_all =
        name_eq(callee, "copy") ||
        (bulk && velo_lang_set_bulk_of(callee->text, callee->text_len,
                                       &bulk_op) != VELO_LANG_SET_BULK_UPDATE);
    if (!reads_all && !tc_shared_txn_op(tc, callee->a, node)) {
        return scalar(TY_ANY);
    }
    if (tc->quiet) { /* the provisional pass must not splice */
        for (size_t i = 0; i < node->items.count; i++) {
            check_expr(tc, node->items.items[i]);
        }
        if (name_eq(callee, "copy")) {
            return tc_shared_plain_twin(recv);
        }
        if (bulk) {
            return scalar(TY_ANY);
        }
        return dict ? deref_or_any(recv.elem) : scalar(TY_NONE);
    }
    /* The receiver, checked once; the arming dies with this check. */
    const size_t mark = tc->narmed;
    if (!splice_method_receiver(tc, (velo_ast_node_t *)node, recv)) {
        tc->narmed = mark;
        return scalar(TY_ANY);
    }
    type_t r = check_call(tc, node); /* shared_free_form, tc_set_bulk_call */
    tc->narmed = mark;
    return r;
}

bool
tc_shared_len(tc_t *tc, const velo_ast_node_t *node, type_t a)
{
    if (!tc_kind_is_shared(a.kind)) {
        return false;
    }
    if (tc->txn != NULL) {
        /* Validating the count would re-run the block on every concurrent
         * insert or delete (DEC-68-18 (b)). */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "`len` of a shared collection inside a transaction");
        return true;
    }
    record_call_kind(tc, node, VELO_AST_CALL_BUILTIN_SHARED_LEN);
    return true;
}

/* Is @p e a collection a block may open: a name, or a field chain off one? */
static bool
txn_path_ok(const velo_ast_node_t *e)
{
    while (e != NULL && e->kind == VELO_AST_ATTR &&
           e->aux != VELO_AST_ATTR_MODULE_MEMBER) {
        e = e->a;
    }
    return e != NULL && e->kind == VELO_AST_IDENT;
}

type_t
tc_shared_plain_twin(type_t t)
{
    if (t.kind == TY_SHARED_SET) {
        return set_of(t.elem);
    }
    if (t.kind == TY_SHARED_LIST) {
        return list_of(t.elem);
    }
    return t.kind == TY_SHARED_DICT ? dict_of(t.key, t.elem) : t;
}

/* A read of every entry of the shared @p handle (@p what: the op or method
 * that reads it) at @p at: refused inside a transaction block, of the
 * block's own collection (a whole-root read) or another (DEC-68-23). False
 * after a refusal. */
static bool
shared_snapshot_ok(tc_t *tc, const velo_ast_node_t *handle,
                   const velo_ast_node_t *at, const char *what)
{
    if (tc->txn == NULL) {
        return true;
    }
    if (velo_lang_shared_same_path(handle, tc->txn->a)) {
        /* As `len`: validating the whole read would re-run the block on
         * every concurrent write (bulk-ops-dream.md, B10). */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "'%s' reads every entry of the block's own shared "
                "collection: not supported inside its transaction block; "
                "compute it before the block",
                what);
    } else {
        /* A second root is never read in a block (DEC-68-23). */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "'%s' reads another shared collection inside a transaction "
                "block (a block reads one collection's root); copy it before "
                "the block with `copy()`",
                what);
    }
    return false;
}

type_t
tc_shared_snapshot(tc_t *tc, velo_ast_node_t *node, size_t i, type_t t,
                   const char *what)
{
    return tc_shared_snapshot_slot(tc, &node->items.items[i], node, t, what);
}

type_t
tc_shared_snapshot_slot(tc_t *tc, velo_ast_node_t **slot,
                        const velo_ast_node_t *at, type_t t, const char *what)
{
    if (!tc_kind_is_shared(t.kind)) {
        return t;
    }
    velo_ast_node_t *x = *slot;
    if (!shared_snapshot_ok(tc, x, at, what)) {
        return scalar(TY_ANY);
    }
    if (tc->quiet) {
        return tc_shared_plain_twin(t); /* the provisional pass: no rewrite */
    }
    velo_ast_node_t *call = derive_named(VELO_AST_CALL, x, NULL, 0);
    velo_ast_node_t *callee = derive_named(VELO_AST_IDENT, x, "copy", 4);
    if (call == NULL || callee == NULL || !ast_items_append(&call->items, x)) {
        velo_ast_free(call);
        velo_ast_free(callee);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, x, "out of memory");
        return scalar(TY_ANY);
    }
    velo_ast_pin_builtin_callee(callee);
    call->a = callee;
    call->flag = true;
    call->derived = true; /* the checker's wrapper, not a written `.copy()` */
    *slot = call;
    /* Typed once; the arming dies with this check (a statement-level use
     * has no enclosing call to drop it). */
    const size_t mark = tc->narmed;
    tc_arm_checked_arg(tc, x, t);
    type_t r = check_expr(tc, call); /* shared_free_form */
    tc->narmed = mark;
    return r;
}

bool
tc_shared_txn_op(tc_t *tc, const velo_ast_node_t *handle,
                 const velo_ast_node_t *at)
{
    if (tc->txn == NULL || velo_lang_shared_same_path(handle, tc->txn->a)) {
        return true;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
            "a transaction commits one collection's root: this operation is "
            "on another shared collection");
    return false;
}

void
tc_check_transaction(tc_t *tc, const velo_ast_node_t *node)
{
    if (tc->txn != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "a transaction inside a transaction (a block commits one "
                "collection's root)");
        return;
    }
    type_t t = check_expr(tc, node->a);
    if (tc->failed) {
        return;
    }
    if (!tc_kind_is_shared(t.kind)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node->a,
                "transaction() is a shared Dict, Set or List method, got %s",
                tn(t));
        return;
    }
    if (!txn_path_ok(node->a)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node->a,
                "a transaction opens a collection held in a name or a field "
                "(`d`, `self.d`)");
        return;
    }
    tc->txn = node;
    check_block(tc, node->b);
    tc->txn = NULL;
}
