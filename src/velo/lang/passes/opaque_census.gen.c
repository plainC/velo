/* SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool */
/* Generated from domain.velo by the C backend (codegen.c). */
/* A LIBRARY unit (--emit-lib): no driver `main`. Each `@export` task
 * has a C entry point at the bottom of this file, declared by the
 * generated header included below. */
#include "velo/lang/fp_contract.h"
#include <stdbool.h>
#include <stdint.h>
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "velo/task.h"
#include "velo/arena.h"
#include "velo/lang/int_ops.h"
#include "velo/lang/coop_tick.h"
#include "velo/lang/cgrt.h"
#include "velo/lang/cgobj.h"
#include "velo/lang/cgexport.h"
#include "opaque_census.gen.h"

typedef struct velo_cgproto {
    int32_t velo__tag;
    void *velo__obj;
} velo_cgproto;
#define VELO_CGPROTO_NONE_TAG (-1)
#define VELO_CGPROTO_REFUSED_TAG (-2)

static inline velo_cgproto *
velo_cgproto_cell(velo_arena_t *velo__arena, velo_cgproto velo__v)
{
    velo_cgproto *velo__c = velo_cgalloc(velo__arena, sizeof *velo__c);
    if (velo__c != NULL) { *velo__c = velo__v; }
    return velo__c; /* NULL only after an OOM latch */
}
static inline velo_cgproto
velo_cgproto_slot_get(int64_t velo__s)
{
    if (velo__s == 0) {
        return (velo_cgproto){VELO_CGPROTO_NONE_TAG, NULL};
    }
    return *(velo_cgproto *)velo__s;
}

/* The binary operators a `Binary` expression's `op` field may carry. */
enum ocpass_ast___M___BinOp {
    ocpass_ast___M___BinOp___S___ADD = 0,
    ocpass_ast___M___BinOp___S___SUB = 1,
    ocpass_ast___M___BinOp___S___MUL = 2,
    ocpass_ast___M___BinOp___S___DIV = 3,
    ocpass_ast___M___BinOp___S___FLOORDIV = 4,
    ocpass_ast___M___BinOp___S___MOD = 5,
    ocpass_ast___M___BinOp___S___POW = 6,
    ocpass_ast___M___BinOp___S___SHL = 7,
    ocpass_ast___M___BinOp___S___SHR = 8,
    ocpass_ast___M___BinOp___S___BITAND = 9,
    ocpass_ast___M___BinOp___S___BITOR = 10,
    ocpass_ast___M___BinOp___S___BITXOR = 11,
    ocpass_ast___M___BinOp___S___EQ = 12,
    ocpass_ast___M___BinOp___S___NE = 13,
    ocpass_ast___M___BinOp___S___LT = 14,
    ocpass_ast___M___BinOp___S___LE = 15,
    ocpass_ast___M___BinOp___S___GT = 16,
    ocpass_ast___M___BinOp___S___GE = 17,
    ocpass_ast___M___BinOp___S___AND = 18,
    ocpass_ast___M___BinOp___S___OR = 19,
    ocpass_ast___M___BinOp___S___IN = 20
};

/* The unary operators a `Unary` expression's `op` field may carry. */
enum ocpass_ast___M___UnOp {
    ocpass_ast___M___UnOp___S___NEG = 0,
    ocpass_ast___M___UnOp___S___INVERT = 1,
    ocpass_ast___M___UnOp___S___NOT = 2,
    ocpass_ast___M___UnOp___S___POS = 3
};

/* How an `Assign` statement combines its target with its value: plain
 * `=`, or a compound form (`+=` `-=` `*=` `/=` `//=` `%=` `**=` `<<=` `>>=`
 * `&=` `|=` `^=`).
 */
enum ocpass_ast___M___AssignOp {
    ocpass_ast___M___AssignOp___S___SET = 0,
    ocpass_ast___M___AssignOp___S___ADD = 1,
    ocpass_ast___M___AssignOp___S___SUB = 2,
    ocpass_ast___M___AssignOp___S___MUL = 3,
    ocpass_ast___M___AssignOp___S___DIV = 4,
    ocpass_ast___M___AssignOp___S___FLOORDIV = 5,
    ocpass_ast___M___AssignOp___S___MOD = 6,
    ocpass_ast___M___AssignOp___S___POW = 7,
    ocpass_ast___M___AssignOp___S___SHL = 8,
    ocpass_ast___M___AssignOp___S___SHR = 9,
    ocpass_ast___M___AssignOp___S___BITAND = 10,
    ocpass_ast___M___AssignOp___S___BITOR = 11,
    ocpass_ast___M___AssignOp___S___BITXOR = 12
};

/* The kind of a `match` arm's `Pattern` (gitea #372). The ordinals
 * mirror the compiler's own pattern kinds one for one; the sequence,
 * mapping and refinement patterns are not curated (a `match` using one
 * anywhere reflects whole as `Opaque`).
 */
enum ocpass_ast___M___PatKind {
    ocpass_ast___M___PatKind___S___WILDCARD = 0,
    ocpass_ast___M___PatKind___S___CAPTURE = 1,
    ocpass_ast___M___PatKind___S___LITERAL = 2,
    ocpass_ast___M___PatKind___S___STRUCT = 3,
    ocpass_ast___M___PatKind___S___OR = 4
};

/* A source position (gitea #358): a 1-based `line`/`col` plus the file
 * `path` it is in -- `""` means the file being compiled, the same
 * NULL-means-main-file convention the runtime's own diagnostics use
 * (`velo_lang_diag_t.path`, docs/lang/resolved-ast.md). Every curated
 * `Expr`/`Stmt` member has its OWN trailing `pos: List[SourcePos] = []` field
 * (never a bare `SourcePos`, which would have no way to say "no position" --
 * see this module's header for why a 0-or-1-element `List` is this
 * module's existing idiom for an optional struct-typed field, e.g.
 * `Type.qualifier`): reflecting a real, already-parsed node fills it with
 * that node's own position; a node a `@macro`'s procedural body
 * CONSTRUCTS from scratch (`Ident("x")`, with no `pos=` argument) leaves
 * it at the default empty list, and reify then falls back to the
 * invocation's own position for it, exactly as every reified node did
 * before this struct existed.
 *
 * Before gitea #358, EVERY node a `@macro`'s procedural body reified --
 * including one reflected whole, unchanged, from the task it decorates --
 * was anchored at the macro's own invocation/decorator line: a runtime
 * fault inside a macro-generated sibling task blamed that one line no
 * matter which of the sibling's OWN statements actually faulted, and a
 * debugger step through it never advanced. `pos` is what lets reify tell
 * "this statement really is the invocation site" (a macro-authored node)
 * apart from "this statement came from the task's own source and should
 * keep reporting its own line" (a reflected one) -- see astvalue.c's
 * `reflect_pos`/`reify_apply_pos` for the two sides of the carry.
 *
 * A struct/task-decorating macro that INSPECTS a decorated declaration's
 * own body (`TaskDecl.body`, `StructDecl` -- see their own docs) and
 * splices some of its statements UNCHANGED into a sibling it returns gets
 * this for free: the spliced statement's `pos` still names its own
 * original line, so a fault or a debugger stop inside it lands there, not
 * on the macro's invocation. A statement the macro's own code BUILT
 * (a fresh `Let`/`If`/...) has no such anchor and keeps reporting the
 * invocation's line -- there is no "original" line to give it.
 */
struct ocpass_ast___M___SourcePos {
    velo_cgstr *path;
    int64_t line;
    int64_t col;
};

/* A type annotation: a name plus its generic arguments -- `List[int]`
 * reflects as `Type(name="List", args=[Type(name="int", args=[])])`; a
 * plain name like `int` has an empty `args`. An ordinary (non-sum)
 * recursive struct, so `args: List[Type]` is the natural, directly
 * self-recursive shape and always lowered natively -- the same
 * `List[<sum>]`-reachable-from-a-member-of-that-sum gap `Expr`/`Stmt`
 * themselves once needed a Nil/Cons workaround for never applied here,
 * since `Type` is not a sum.
 *
 * `extents` (gitea #50 TM-S4, docs/tensor-macro-design.md DEC-TM-6) is a
 * SEPARATE, additive field carrying a bracketed SHAPE list faithfully, as
 * the extent EXPRESSIONS it actually is rather than as more `Type`s:
 * `Tensor[F32, [2, 3]]` reflects as `Type("Tensor", [Type("F32", [])],
 * [Int("2"), Int("3")])` -- `args` holds only the dtype, and `extents`
 * holds the shape bracket's own elements in order (an `Int` for a literal
 * extent, an `Ident` for a T4b dimension variable, or any other curated
 * `Expr` a folded shape expression like `2 + 2` reflects to). Before this
 * field existed, `reflect_type` walked a shape-bracket `[2, 3]` node the
 * same way it walks a nested type, which read the LIST node's own (empty)
 * name and its children's digit text as if they were nested types --
 * `Type("", [Type("2", []), Type("3", [])])`: present, but unreadable as
 * an actual extent value and impossible to reify back into a real shape
 * (a `Type` always reified to a type-annotation node, never to the
 * `VELO_AST_LIST` a shape bracket actually is). `extents` defaults to `[]`
 * so every existing two-argument `Type(name, args)` construction (every
 * item-macro case already in this tree) still compiles unchanged; it is
 * populated ONLY for a bracket argument that is itself a `[...]` list (a
 * `Tensor[...]`-style shape), never for a bare, unbracketed extent
 * (`Array[F32, 8]`'s `8`) -- that spelling is semantically DIFFERENT (the
 * checker refuses a bracketed shape list on `Array` outright: "an Array
 * takes a LENGTH, not a shape list"), so leaving it in `args` exactly as
 * before keeps `extents`'s own presence an unambiguous signal that
 * reifying this `Type` must re-wrap it in a `[...]` list, never emit a
 * bare item -- see `reify_type`'s doc in `astvalue.c`. A rank-1
 * `Tensor[F32, [4]]` still reflects with a one-element `extents` (not
 * folded into `args`), preserving the brackets an `Array` never had.
 *
 * `errors` (gitea #323 S2, found by the corpus-wide round-trip sweep) is a
 * second additive, trailing field, defaulting to `[]`: a FALLIBLE return
 * annotation (`-> T ! E1 | E2`) is not a plain `VELO_AST_TYPE` node at all
 * -- it is a distinct `VELO_AST_ERRUNION_TYPE` (`a` = the ok type, `items`
 * = the declared error type names), and before this field existed
 * `reflect_type` read such a node's OWN (empty) `text`/`items` as if it
 * were an ordinary type, silently reflecting `T ! E` as a bogus, nameless
 * `Type` with the ERROR names misread as generic ARGS and the real ok type
 * `T` dropped entirely -- caught as a structural MISMATCH (and worse, a
 * downstream crash) on every fallible task in the corpus. A `Type` with a
 * non-empty `errors` therefore reflects the ERRUNION_TYPE shape whole: its
 * own `name`/`args`/`extents` describe the OK type exactly as they would
 * for a plain annotation, and `errors` holds each declared error type,
 * reflected the same way (plain names, so each is a `Type` with empty
 * `args`/`extents` of its own). REIFY mirrors this: a non-empty `errors`
 * mints an `ERRUNION_TYPE` wrapping a plain `TYPE` node built from
 * `name`/`args`/`extents` as `a`, with `items` built from `errors` --
 * never ambiguous with a real `Type` argument list, the same way
 * `extents`'s own presence is never ambiguous with `args`.
 *
 * `qualifier` (gitea #323 S2) is a third additive, trailing field,
 * defaulting to `[]`: a DOTTED type `module.Name` (gitea #26 slice 2)
 * stores the module name as a child `VELO_AST_TYPE` in `a` (parser.c's own
 * comment: "Store the module qualifier as a child TYPE node in `a`"), and
 * before this field existed `reflect_type` never read `node->a` for a
 * plain `VELO_AST_TYPE` at all, so `pq.Conn` silently reflected as a bare
 * `Conn` -- caught as a structural MISMATCH on every stdlib-qualified
 * parameter/field type in the corpus. 0 or 1 element, the same
 * 0-or-1-List idiom `func_ret` below uses, never ambiguous with `args`
 * for the same reason `extents` is not. REIFY: a non-empty `qualifier`
 * reifies its single element and assigns it to the minted node's own `a`.
 *
 * `is_func`/`func_ret` (gitea #323 S2) are a fourth and fifth additive,
 * trailing field pair, each defaulting to `False`/`[]`: a FUNCTION type
 * `(T0, T1) -> R` (a value-typed parameter like `h: (Request) -> Response`)
 * is not a `VELO_AST_TYPE` at all -- it is a distinct `VELO_AST_FUNC_TYPE`
 * (`items` = the parameter types, `a` = the return type), and before these
 * fields existed it suffered the exact same misreading `errors` now fixes
 * for `ERRUNION_TYPE`: the parameter types were read as if they were
 * generic `args` of a nameless type, and the real return type was dropped.
 * `is_func = True` reflects a `FUNC_TYPE`'s whole shape: `args` holds the
 * reified parameter types (reusing the existing field -- a function type
 * has no OTHER use for generic arguments), and `func_ret` holds exactly
 * one element, the reified return type (the same 0-or-1-List idiom
 * `qualifier` above uses). REIFY: `is_func = True` mints a `FUNC_TYPE`
 * with `items` built from `args` and `a` built from `func_ret[0]`
 * (refused -- a reification error, not a silently empty return type -- if
 * `func_ret` is empty, since a function type always has one).
 *
 * `is_shared` is the `shared` type qualifier (`shared Dict[str, int]`,
 * DEC-68-24), defaulting to `False`: it reflects the TYPE node's flag and
 * reifies back onto it.
 *
 * `nullable` is the optional type `T | None` (docs/optional-design.md
 * DEC-OPT-13), defaulting to `False`: `int | None` reflects as
 * `Type(name="int", args=[], nullable=True)`, and reify wraps the held
 * type in the optional node before any `errors` wrap, so
 * `-> int | None ! E` round-trips.
 */
struct ocpass_ast___M___Type {
    velo_cgstr *name;
    velo_list_i64 *args;
    velo_list_i64 *extents;
    velo_list_i64 *errors;
    velo_list_i64 *qualifier;
    int64_t is_func;
    velo_list_i64 *func_ret;
    int64_t is_shared;
    int64_t nullable;
};

/* A bare name reference, e.g. `x`. `builtin` is True for a name the
 * front end PINNED to the builtin of that name (gitea #442/#445): a user
 * binding of the same name in scope does not capture it. Reflect sets it
 * from the pin, reify re-pins when it is True and refuses a True on a name
 * that is not a builtin; a macro-built `Ident("x")`
 * is unpinned. It follows `pos`, so a positional pattern is
 * `Ident(name, pos, builtin)`.
 */
struct ocpass_ast___M___Ident {
    velo_cgstr *name;
    velo_list_i64 *pos;
    int64_t builtin;
};

/* An integer literal, held as its RAW source digits (so a hex/octal/
 * binary prefix or a value wider than fits an int64 round-trips exactly;
 * digit-group underscores are NOT part of the language, `1_000` is a parse
 * error) -- nothing here parses it to an int64. One leading `-` is
 * accepted in a macro-built text (`Int(str(0 - 3))`).
 */
struct ocpass_ast___M___Int {
    velo_cgstr *text;
    velo_list_i64 *pos;
};

/* A float literal, held as its RAW source digits. One leading `-` is
 * accepted in a macro-built text (`Float("-2.5")`), as for `Int`.
 */
struct ocpass_ast___M___Float {
    velo_cgstr *text;
    velo_list_i64 *pos;
};

/* A string literal, held as its RAW source text INCLUDING the
 * surrounding quotes -- mirrors `velo_ast_node_t`'s own borrowed `text`
 * slice for a STRING node, so reflect/reify need no escape/unescape pass.
 */
struct ocpass_ast___M___Str {
    velo_cgstr *text;
    velo_list_i64 *pos;
};

/* A `True`/`False` literal. */
struct ocpass_ast___M___Bool {
    int64_t value;
    velo_list_i64 *pos;
};

/* The `None` literal. Carries no fields. */
struct ocpass_ast___M___NoneLit {
    velo_list_i64 *pos;
};

/* A character literal `'…'`, held as its RAW source text INCLUDING the
 * surrounding quotes (one code point) -- mirrors `Str.text`'s own "no
 * escape/unescape pass" convention (gitea #323 S3).
 */
struct ocpass_ast___M___Char {
    velo_cgstr *text;
    velo_list_i64 *pos;
};

/* A bytes literal `b"…"` (gitea #356), held as its RAW source text
 * INCLUDING the `b` prefix and quotes (gitea #323 S3) -- mirrors
 * `Str.text`'s own convention; both backends re-decode the body with
 * `velo_lang_bytes_unescape`, so this module carries it losslessly
 * rather than pre-decoding it itself.
 */
struct ocpass_ast___M___Bytes {
    velo_cgstr *text;
    velo_list_i64 *pos;
};

/* A duration literal, e.g. `50ms` (gitea #323 S3), held as its RAW
 * source text -- mirrors `Int.text`'s own "no parsing here" convention.
 * Found live curating `Sleep` below: before this struct existed,
 * `sleep 50ms`'s own duration reflected as `Opaque` (a NEW gap the
 * census would otherwise have reported, since `Sleep` used to swallow
 * its whole statement, duration included, into one Opaque clone).
 */
struct ocpass_ast___M___Duration {
    velo_cgstr *text;
    velo_list_i64 *pos;
};

/* A binary operator expression: `lhs op rhs`. */
struct ocpass_ast___M___Binary {
    enum ocpass_ast___M___BinOp op;
    velo_cgproto lhs;
    velo_cgproto rhs;
    velo_list_i64 *pos;
};

/* A unary operator expression: `op operand`. */
struct ocpass_ast___M___Unary {
    enum ocpass_ast___M___UnOp op;
    velo_cgproto operand;
    velo_list_i64 *pos;
};

/* One `name=value` keyword argument (gitea #184), e.g. inside a
 * `Call`'s `kwargs` below or a decorator `Meta`'s own `kwargs`.
 */
struct ocpass_ast___M___KwArg {
    velo_cgstr *name;
    velo_cgproto value;
};

/* A call expression: `callee(args...)`, with its POSITIONAL arguments
 * in `args` and any KEYWORD arguments (`callee(a, b, name=value)`, gitea
 * #184) in `kwargs` -- a trailing, additive field defaulting to `[]`, so
 * every existing two-argument `Call(callee, args)` construction still
 * compiles unchanged and a call with no keyword arguments reflects
 * identically to before this field existed.
 *
 * `kwargs` is threaded OUT of the parser's own `items` (where a keyword
 * argument lives as a `VELO_AST_KWARG` child, interleaved after every
 * positional one) into this separate, parallel list -- never ambiguous
 * about ORDER, because the checker refuses a positional argument
 * following a keyword one for every call in the language (`ast.c`'s
 * `velo_ast_bind_call`: "a positional argument cannot follow a keyword
 * argument"), so `args` followed by `kwargs` always reconstructs the
 * original `items` order exactly. Before this field existed, a `Call`
 * with ANY keyword argument reflected as `Opaque` outright (the gitea
 * #323 S2 baseline's CALL row) -- `kwargs` being non-empty is now the
 * only difference from an ordinary call.
 */
struct ocpass_ast___M___Call {
    velo_cgproto callee;
    velo_list_i64 *args;
    velo_list_i64 *kwargs;
    velo_list_i64 *pos;
};

/* An attribute access: `base.name`. */
struct ocpass_ast___M___Attr {
    velo_cgproto base;
    velo_cgstr *name;
    velo_list_i64 *pos;
};

/* A single-argument subscript: `base[index]`. A multi-argument bracket
 * (`t[i, j]`, or an explicit generic instantiation like `f[8,4]`) is a
 * `MultiIndex`, not this struct -- see below.
 */
struct ocpass_ast___M___Index {
    velo_cgproto base;
    velo_cgproto index;
    velo_list_i64 *pos;
};

/* A multi-argument bracket: `base[indices[0], indices[1], ...]` -- a
 * rank-N tensor subscript like `t[i, j]` (gitea #50 TM-S2,
 * docs/tensor-macro-design.md DEC-TM-5), and equally an explicit generic
 * instantiation like `f[8, 4]` (the same node shape the checker already
 * refuses on a non-generic base; reifying a reflected `f[8, 4]` back is
 * refused identically, no new ambiguity). One WITH a keyword argument
 * (`Tensor[F32, [2,3], device=host]`) is still not curated and reflects as
 * `Opaque`.
 */
struct ocpass_ast___M___MultiIndex {
    velo_cgproto base;
    velo_list_i64 *indices;
    velo_list_i64 *pos;
};

/* A postfix try-propagate expression: `value!`. Checked and lowered by
 * both backends exactly as a hand-written `!` is -- a `Propagate` at
 * anything but a `Let`/assign/return ROOT declines native lowering
 * (`native_tryprop_root_ok`), and the enclosing task's error set must
 * include the propagated error, same as the source form.
 */
struct ocpass_ast___M___Propagate {
    velo_cgproto value;
    velo_list_i64 *pos;
};

/* A list literal: `[elements...]`. */
struct ocpass_ast___M___ListLit {
    velo_list_i64 *elements;
    velo_list_i64 *pos;
};

/* A tuple literal: `(elements...)`. */
struct ocpass_ast___M___TupleLit {
    velo_list_i64 *elements;
    velo_list_i64 *pos;
};

/* A set literal: `{elements...}` (gitea #323 S3) -- `set()` is the
 * empty set (an empty `{}` is an empty DICT instead, so there is no
 * ambiguity -- see `DictLit`'s own doc and `velo_ast_node_t`'s
 * VELO_AST_SET/VELO_AST_DICT doc).
 */
struct ocpass_ast___M___SetLit {
    velo_list_i64 *elements;
    velo_list_i64 *pos;
};

/* A dict literal: `{k0: v0, k1: v1, ...}` (gitea #323 S3) -- `keys`/
 * `values` are PARALLEL lists, same length, in source order (the
 * parser's own alternating `items`, split into two for the same reason
 * `Call.args`/`Call.kwargs` are split rather than left interleaved). An
 * empty `{}` is an empty dict (both lists empty); an empty SET is
 * written `set()` instead, so a `DictLit` with no keys is never
 * ambiguous with an empty `SetLit`.
 */
struct ocpass_ast___M___DictLit {
    velo_list_i64 *keys;
    velo_list_i64 *values;
    velo_list_i64 *pos;
};

/* A conditional (ternary) EXPRESSION (gitea #177, gitea #323 S3):
 * `then_expr if cond else else_expr` -- the expression-shaped twin of
 * `If`'s cond/then/else triple, read as a VALUE instead of run as a
 * statement. A chained `a if c1 else b if c2 else d` reflects with
 * `else_expr` itself a `Cond` (right-associative), exactly as the
 * source parses -- unlike `If`'s `elif`, there is no normalization to
 * document here.
 */
struct ocpass_ast___M___Cond {
    velo_cgproto cond;
    velo_cgproto then_expr;
    velo_cgproto else_expr;
    velo_list_i64 *pos;
};

/* A slice expression: `base[start:stop:step]` (gitea #323 S3) -- any
 * of `start`/`stop`/`step` may be omitted (`has_start`/`has_stop`/
 * `has_step` tell an omitted bound apart from an explicit, literal
 * `0`).
 */
struct ocpass_ast___M___Slice {
    velo_cgproto base;
    int64_t has_start;
    velo_cgproto start;
    int64_t has_stop;
    velo_cgproto stop;
    int64_t has_step;
    velo_cgproto step;
    velo_list_i64 *pos;
};

/* A node outside the curated `ast` surface -- an internal
 * `velo_ast_node_t` kind this module does not name, or one `ast.h` grows
 * later. A macro may carry and splice an `Opaque` value but not inspect
 * it: `handle` is a marshaller-private key, meaningful only to the C call
 * that produced it, and carries no meaning across two separate reflect
 * calls. Shared by both `Expr` and `Stmt` (a struct may be a member of more
 * than one sum type).
 */
struct ocpass_ast___M___Opaque {
    int64_t handle;
    velo_list_i64 *pos;
};

/* A local declaration: `[mut] name[: type_ann] [= init]`. */
struct ocpass_ast___M___Let {
    velo_cgstr *name;
    int64_t mutable;
    int64_t has_type;
    struct ocpass_ast___M___Type *type_ann;
    int64_t has_init;
    velo_cgproto init;
    velo_list_i64 *pos;
};

/* An assignment statement: `target op value` (`op` distinguishes plain
 * `=` from the compound forms).
 */
struct ocpass_ast___M___Assign {
    velo_cgproto target;
    enum ocpass_ast___M___AssignOp op;
    velo_cgproto value;
    velo_list_i64 *pos;
};

/* An expression evaluated for its effect, its value discarded. */
struct ocpass_ast___M___ExprStmt {
    velo_cgproto value;
    velo_list_i64 *pos;
};

/* A `return`, with or without a value. */
struct ocpass_ast___M___Return {
    int64_t has_value;
    velo_cgproto value;
    velo_list_i64 *pos;
};

/* A `fail value` statement -- raises the enclosing task's declared
 * error type. Checked by the ordinary `fail` arm against the enclosing
 * task's `! E` set at the splice site, and lowered by both backends'
 * existing `fail` arms; a macro-emitted `Fail` needs no arm of its own in
 * either the checker or a backend.
 */
struct ocpass_ast___M___Fail {
    velo_cgproto value;
    velo_list_i64 *pos;
};

/* An `if`/`elif`/`else` chain. `else_body` is empty for no `else`; an
 * `elif` reflects into a ONE-ELEMENT `else_body` whose sole statement is
 * another `If` -- exactly how an explicit `else:` containing a single `if`
 * parses, which is what `elif` already desugars to in the grammar, so this
 * loses no distinction the source itself preserves.
 */
struct ocpass_ast___M___If {
    velo_cgproto cond;
    velo_list_i64 *then_body;
    velo_list_i64 *else_body;
    velo_list_i64 *pos;
};

/* A `while` loop, with an optional `as name` label.
 *
 * `is_coop` (gitea #323 S2, found by the corpus-wide round-trip sweep) is
 * an additive, trailing field defaulting to `False`, so every existing
 * `While(cond, body, has_label, label)` construction still compiles
 * unchanged. A `coop while` loop (a COOPERATIVE loop that yields to the
 * scheduler after a tick budget) is NOT a distinct node kind -- it is the
 * ordinary `VELO_AST_WHILE` with `node->flag` set (parser.c's own comment:
 * "The loop node is the ordinary FOR/WHILE with `flag` set"), and before
 * this field existed `flag` was not reflected at all, so a `coop while`
 * silently reified as an ORDINARY (non-cooperative) one -- a real semantic
 * change, not merely a lost diagnostic, caught on every `coop while` in the
 * corpus. REFLECT: `node->flag`. REIFY: sets the minted node's own
 * `flag`.
 */
struct ocpass_ast___M___While {
    velo_cgproto cond;
    velo_list_i64 *body;
    int64_t has_label;
    velo_cgstr *label;
    int64_t is_coop;
    velo_list_i64 *pos;
};

/* A single-target `for name[: type_ann] in iterable [as label]` loop.
 * Multi-target `for a, b in ...` is not curated and reflects as `Opaque`.
 *
 * `is_coop` (gitea #323 S2) is an additive, trailing field defaulting to
 * `False`, mirroring `While.is_coop` exactly -- see its doc for the full
 * argument (a `coop for` loop is the ordinary `VELO_AST_FOR` with
 * `node->flag` set, and reified as an ordinary, non-cooperative loop
 * without this field).
 */
struct ocpass_ast___M___For {
    velo_cgstr *var_name;
    int64_t has_type;
    struct ocpass_ast___M___Type *var_type;
    velo_cgproto iterable;
    velo_list_i64 *body;
    int64_t has_label;
    velo_cgstr *label;
    int64_t is_coop;
    velo_list_i64 *pos;
};

/* A statement block. */
struct ocpass_ast___M___Block {
    velo_list_i64 *body;
    velo_list_i64 *pos;
};

/* A statement that does nothing, on purpose. Carries no fields. */
struct ocpass_ast___M___Pass {
    velo_list_i64 *pos;
};

/* A `break` statement (gitea #323 S3), optionally naming the loop to
 * exit (`break name`, gitea #63) -- `has_label` tells an explicit label
 * apart from an unlabeled `break` exiting the innermost enclosing loop.
 */
struct ocpass_ast___M___Break {
    int64_t has_label;
    velo_cgstr *label;
    velo_list_i64 *pos;
};

/* A `continue` statement (gitea #323 S3), optionally naming the loop
 * to continue (`continue name`, gitea #63) -- mirrors `Break`'s own
 * `has_label`/`label` exactly.
 */
struct ocpass_ast___M___Continue {
    int64_t has_label;
    velo_cgstr *label;
    velo_list_i64 *pos;
};

/* The timer park a statement `time.sleep(<duration>)` is (gitea #323
 * S3). It does not keep the qualifier written, so its source is
 * `time.sleep(...)`, which re-parses where `import time` is in scope.
 */
struct ocpass_ast___M___Sleep {
    velo_cgproto duration;
    velo_list_i64 *pos;
};

/* A `defer:` / `errdefer:` block (gitea #323 S3) -- `on_error_only`
 * tells the two apart (an `errdefer` body runs only on an
 * error-propagation exit).
 */
struct ocpass_ast___M___Defer {
    velo_list_i64 *body;
    int64_t on_error_only;
    velo_list_i64 *pos;
};

/* A structured-concurrency scope (gitea #372): `with Domain([deadline]
 * [, isolate=<literal>]) as name:` then `body`. `has_deadline` tells an
 * unbounded `Domain()` apart from one with a deadline expression (ms; a
 * `None` literal deadline is unbounded too, `Domain(None)`);
 * `has_isolate` tells an omitted `isolate=` apart from an explicit one
 * (the checker requires `isolate` to be a `Bool` literal). The file
 * form `with open(...) as f:` is not this node: the parser desugars it
 * into a block and a `defer`, which reflect as those.
 */
struct ocpass_ast___M___With {
    velo_cgstr *name;
    int64_t has_deadline;
    velo_cgproto deadline;
    int64_t has_isolate;
    velo_cgproto isolate;
    velo_list_i64 *body;
    velo_list_i64 *pos;
};

/* One `match` arm pattern (gitea #372), a plain recursive struct like
 * `Type`. `kind` says which fields are read: `WILDCARD` (`_`) none;
 * `CAPTURE` binds `name`; `LITERAL` compares against `literal`'s one
 * element (a literal or an enum member); `STRUCT` is `name(p0, ...)`
 * with `subpatterns` matched positionally, `name` spelled `mod.Name` for a
 * module-qualified one; `OR` is `p0 | p1 | ...` over `subpatterns`. `pos`
 * is the same zero-or-one source position every curated `Expr`/`Stmt`
 * member carries (`SourcePos`).
 */
struct ocpass_ast___M___Pattern {
    enum ocpass_ast___M___PatKind kind;
    velo_cgstr *name;
    velo_list_i64 *literal;
    velo_list_i64 *subpatterns;
    velo_list_i64 *pos;
};

/* One `case pattern [if guard]:` arm of a `Match` (gitea #372).
 * `has_guard` tells an unguarded arm apart from one whose guard is
 * present; `pos` as on `Pattern`.
 */
struct ocpass_ast___M___MatchArm {
    struct ocpass_ast___M___Pattern *pattern;
    int64_t has_guard;
    velo_cgproto guard;
    velo_list_i64 *body;
    velo_list_i64 *pos;
};

/* A `match subject:` statement (gitea #372): `arms` are tried in
 * order and the first matching one runs. A `match` with any uncurated
 * pattern kind (see `PatKind`) reflects whole as `Opaque`.
 */
struct ocpass_ast___M___Match {
    velo_cgproto subject;
    velo_list_i64 *arms;
    velo_list_i64 *pos;
};

/* A task/method parameter: a name, its declared type, and whether it was
 * declared `mut` (gitea #50 TM-S3, `Param.mutable` -- additive, defaults to
 * `False`). BOTH directions since TM-S3: the marshaller reifies a Param
 * into a real parameter node (an item macro's OUTPUT, unchanged since S4)
 * and, new in TM-S3, reflects one out of an existing task's parameter list
 * (a task item macro's INPUT, via `TaskDecl.params` below) -- `mutable` is
 * what lets such a macro see a `mut` parameter for what it is, e.g. to
 * decide whether it may write through it. `mutable` is additive and
 * defaults to `False`, so every existing two-argument
 * `Param(name, type_ann)` construction still compiles unchanged.
 *
 * `keyword_only`/`has_default`/`is_vararg` (gitea #50 TM-S7,
 * docs/tensor-macro-design.md DEC-TM-9) are three more additive, trailing
 * fields with the same `False` default and the same "existing construction
 * still compiles unchanged" guarantee -- the residual reflection gap
 * `@autograd`'s own TM-S5/S6 census found and could not close without
 * compiler-C work (see `autograd.velo`'s module header for the full
 * argument this closes). REFLECT: `keyword_only` = the param followed a
 * bare `*,` separator (`parse_fn_tail`'s own "mark keyword-only",
 * `p->op == VELO_TOK_STAR`); `has_default` = the param carries a
 * `= <expr>` default (`p->b != NULL`) -- the default EXPRESSION itself is
 * NOT carried (no field holds it), only its presence; `is_vararg` = the
 * param is `*args` or `**kwargs` (`p->aux != VELO_AST_PARAM_NORMAL`,
 * folding the two collector kinds into one bool the same way the C
 * builtin's own single combined refusal does -- neither kind's calling
 * convention is representable as an ordinary parameter, so a consumer
 * needs only to know "not ordinary", never which collector). REIFY (an
 * item macro's OUTPUT): `keyword_only = True` is supported (mints an
 * ordinary `VELO_AST_PARAM` with `op = VELO_TOK_STAR`, cheap -- no value
 * to carry, just a flag); `has_default = True` and `is_vararg = True` are
 * each REFUSED (there is no default VALUE captured to reify a `has_default`
 * param's initializer from, and `is_vararg` cannot say which of `*args`/
 * `**kwargs` to mint) -- constructing either is a reification error naming
 * the field, not a silently wrong or dropped parameter. Still narrower than
 * a real parameter in exactly this one remaining way: an item macro may
 * OBSERVE that a reflected parameter is vararg/keyword-only/defaulted, and
 * may reify a NEW keyword-only one, but may not fabricate a new defaulted
 * or vararg one from nothing -- the same v1 boundary macro system S3 always
 * drew at `Expr`-only procedural-macro parameters, now precisely at the
 * field level instead of by omission.
 *
 * `has_type` (gitea #323 S2, found by the corpus-wide round-trip sweep) is
 * a seventh, additive, trailing field defaulting to `True`, so every
 * existing construction up to the full positional
 * `Param(name, type_ann, mutable, keyword_only, has_default, is_vararg)`
 * still compiles unchanged. A parameter's colon-type is actually OPTIONAL
 * in the grammar (`parse_param`: `if accept(COLON): n->a = parse_type()`),
 * not just for `self` -- the checker happens to require an explicit
 * annotation on every OTHER parameter today, but the AST shape itself does
 * not encode that as a certainty, and `self`/an enum method's receiver
 * param is a real, common case that reaches this field with no annotation
 * at all. Before this field existed, `type_ann` alone could not tell "no
 * annotation" apart from a real one (`reflect_type(NULL)` and a `Type`
 * with an empty name are the same value), so every `self` parameter
 * reified with a spurious, empty-named type node instead of staying
 * unannotated -- caught as a structural MISMATCH on every single `def`
 * method in the corpus. REFLECT: `p->a != NULL`. REIFY: `type_ann` is read
 * (and `reify_type` called) only when `has_type = True`; the minted
 * `VELO_AST_PARAM`'s own `a` is left `NULL` otherwise, exactly as a
 * hand-parsed `self` parameter's is -- never refused, since an unannotated
 * parameter is an ordinary, legal shape, not a v1 boundary.
 *
 * `positional_only` (naming R31) is an eighth, additive, trailing field
 * defaulting to `False`: the parameter sits before a bare `/` in the list
 * (`task f(a, b, /, c)` gives `a` and `b` `positional_only = True`).
 * REFLECT: the parser's marking (`op == VELO_TOK_SLASH`) on every
 * parameter before the `/`. REIFY: the `True` parameters must form a
 * PREFIX of the list and none of them may be `keyword_only`; each is
 * marked as the parser marks it, so the `/` survives the round trip.
 */
struct ocpass_ast___M___Param {
    velo_cgstr *name;
    struct ocpass_ast___M___Type *type_ann;
    int64_t mutable;
    int64_t keyword_only;
    int64_t has_default;
    int64_t is_vararg;
    int64_t has_type;
    int64_t positional_only;
};

/* One `@name` / `@name[args]` DECORATOR attribute written above a
 * `TaskDecl` (gitea #323 S3, `TaskDecl.metas` below) -- e.g.
 * `@priority[HIGH]` or the bracketed, keyword-bearing
 * `@extern[header="matrix.h"]`. A task's own `metas` list only ever
 * holds the DECORATOR form (`node->metas`, `ast.h`'s own doc: "each a
 * VELO_AST_META node with flag false") -- the INVOCATION form
 * (`@compile_error(...)`) lives in a PROGRAM's separate `actions` list,
 * never a task's `metas`, so this struct never needs a bracket-vs-paren
 * bit to tell the two apart.
 *
 * `args`/`kwargs` split the attribute's bracket arguments exactly as
 * `Call.args`/`Call.kwargs` do (gitea #184) -- the same
 * positional-then-keyword threading, reusing `KwArg`. INPUT only (like
 * `Field`/`StructDecl`): reflected for a decorated task's own
 * inspection; REIFY mints a fresh, unvalidated `@name`-shaped node from
 * whatever `name`/`args`/`kwargs` a macro supplies -- never checked
 * against `meta.c`'s own per-attribute rules at reify time (the same
 * honesty an `Opaque` value already carries: carried structurally, not
 * validated).
 */
struct ocpass_ast___M___Meta {
    velo_cgstr *name;
    velo_list_i64 *args;
    velo_list_i64 *kwargs;
};

/* A task: a name, a parameter list, an optional return type, and a
 * body. BOTH directions since gitea #50 TM-S3 (docs/tensor-macro-design.md
 * DEC-TM-7): REIFIED when an item macro constructs one as OUTPUT -- reified
 * as an ordinary declaration and, for a struct-decorating macro, injected
 * onto the decorated struct's own method list via the same primitive
 * `@derive` uses (`derive_inject`); for a TASK-decorating macro, APPENDED
 * as a new top-level sibling task instead (never replacing the decorated
 * task) -- either way it is checked, monomorphized and lowered exactly
 * like hand-written code, no backend ever sees a TaskDecl VALUE, only the
 * real declaration it reifies to. REFLECTED when an item macro's signature
 * takes `TaskDecl` as its first parameter: the DECORATED task, given to the
 * macro STRUCTURALLY (`body: List[Stmt]` is the syntactic body, never a
 * resolved type or evaluated value -- this band runs before Pass 1, same
 * posture as `StructDecl.fields`'s `type_ann`). A PROCEDURAL item macro
 * returns `List[TaskDecl]` directly (an empty list is legal -- "no
 * siblings added"); there is no separate list-cell type, since `TaskDecl`
 * is an ordinary (non-sum) struct.
 *
 * `doc` (gitea #50 TM-S7, docs/tensor-macro-design.md DEC-TM-9) is a
 * sixth, additive, trailing field with an empty-string default, so every
 * existing positional `TaskDecl(name, params, has_ret, ret_type, body)`
 * construction still compiles unchanged. It carries the RAW, quoted
 * docstring lexeme -- the same "raw source text INCLUDING the surrounding
 * quotes" convention `Str.text` already uses, so no escape/unescape pass
 * is needed here either. REFLECT: the decorated task's own `node->doc`
 * (ast.h) verbatim, or empty when the task has none. REIFY: when
 * non-empty, minted directly onto the new declaration's docstring slot --
 * but ONLY when it is well-formed, opening and closing with three
 * double-quote characters each (CLAUDE.md's Docstrings invariant: always
 * triple-quoted, since the C backend's comment reflow relies on that with
 * no fallback), else reification is refused rather than minting a
 * docstring slot the rest of the compiler cannot trust. An item macro that
 * wants its synthesized sibling to carry a docstring (and so print no "no
 * docstring" NOTE) must therefore write the surrounding quote characters
 * itself, the same three-quote-delimited form a hand-written docstring
 * uses.
 *
 * `is_async` (gitea #50 TM-S7, DEC-TM-9 review follow-up) is a seventh,
 * additive, trailing field defaulting to `False`, so every existing
 * positional `TaskDecl(name, params, has_ret, ret_type, body[, doc])`
 * construction still compiles unchanged. REFLECT: the decorated task's
 * own `node->flag` (ast.h's async marker on a TASK_DECL) verbatim --
 * closes the one shape `@grad`'s own refusal fence could not previously
 * tell apart from a synchronous task, since nothing reflected it.
 * REIFY: set unconditionally on the minted declaration's own `flag` --
 * an item macro is free to synthesize an async sibling exactly as a
 * hand-written one could be declared async; nothing about minting a
 * TASK_DECL makes async illegal, so this field is never refused.
 *
 * `has_body` (gitea #323 S2, found by the corpus-wide round-trip sweep) is
 * an eighth, additive, trailing field defaulting to `True`, so every
 * existing construction up to the full positional `TaskDecl(name, params,
 * has_ret, ret_type, body, doc, is_async)` still compiles unchanged. A
 * BODY-LESS task (an `@extern`/`@native` binding -- common in the stdlib's
 * FFI-heavy modules, e.g. `tlslang.velo`'s OpenSSL bindings) has
 * `node->b == NULL`; before this field existed `body: List[Stmt]` alone
 * could not tell that apart from an ordinary task with a genuinely EMPTY
 * body (both reflect to `[]`), so every body-less task reified with a
 * spurious, empty `{}` body -- caught as a structural MISMATCH on every
 * `@extern` task in the corpus. REFLECT: `node->b != NULL`. REIFY: a BLOCK
 * is minted (and `body` reified into it) only when `has_body = True`; the
 * minted `VELO_AST_TASK_DECL`'s own `b` is left `NULL` otherwise. This
 * narrows, not widens, what reify can produce: the `@extern`/`@native`
 * DECORATOR that makes a body-less task legal is a META attribute, not
 * curated by this module (see the module header), so a `has_body = False`
 * result is a structurally faithful but NOT by itself a re-checkable
 * declaration -- the same documented posture as an `Opaque` value, which
 * this module has always been honest about carrying without fully
 * understanding.
 *
 * `is_generator` (gitea #323 S2, review follow-up) is a ninth, additive,
 * trailing field defaulting to `False`: a generator task (`-> yields T`)
 * carries its own dedicated `node->is_generator` marker (ast.h), separate
 * from `node->flag`'s `is_async` -- its return annotation is rewritten to
 * `List[T]` by the parser, but the body keeps its `yield` statements
 * (themselves uncurated, so they reflect as `Opaque` inside `body`). Before
 * this field existed, reify always produced an ORDINARY (non-generator)
 * task, silently dropping the marker -- found by the corpus-wide
 * round-trip once its comparator was extended to check it.
 *
 * `metas` (gitea #323 S3) is a TENTH, additive, trailing field
 * defaulting to `[]`: the decorated task's own `@name`/`@name[args]`
 * attributes (`node->metas`, ast.h), reflected structurally, in source
 * order. Before this field existed, `TaskDecl` curated no decorator
 * surface at all, so a decorated task was a documented, unconditional
 * reflect/reify DECLINE (the gitea #323 S2 round-trip's own
 * `check_one_task`) -- every `@extern`/`@native`/`@priority`/... task
 * in the corpus, which is most of the stdlib's own FFI-heavy modules.
 * REIFY mints exactly the `metas` list it is handed, with NOTHING added
 * implicitly.
 *
 * This default is deliberate, not merely convenient: a TASK-decorating
 * item macro's sibling is `metas=[]` unless its OWN construction asks
 * otherwise, so a sibling built from `TaskDecl(td.name + "_x", td.params,
 * ..., body)` -- every existing call shape in this tree, `@tensor_opt`'s
 * own `tensoropt.velo` included -- NEVER silently inherits the
 * decorated task's own decorators. A macro wanting its sibling to
 * carry (a filtered copy of) the original's decorators must pass
 * `metas=` explicitly. This matters beyond tidiness: a decorator that
 * is ITSELF the invoking item macro (`@tensor_opt` decorating `foo`
 * produces a sibling `foo_opt`) would, if inherited by default, leave
 * `foo_opt` ALSO decorated with `@tensor_opt` -- and a later check of
 * that sibling would invoke the very same macro on it again, recursing
 * without end. The safe default closes that trap structurally rather
 * than by every macro author remembering to filter it out.
 *
 * `type_params` is an ELEVENTH, additive,
 * trailing field defaulting to `[]`: the names of a generic task's
 * `[T, U]`, in order, so a generic task round-trips. REFLECT: each type
 * parameter's name; a bound or a value parameter's annotation (`[T: P]`,
 * `[N: int]`) is not carried. REIFY: a non-empty list makes the minted
 * task generic over those plain names, in order; an empty name is
 * refused.
 */
struct ocpass_ast___M___TaskDecl {
    velo_cgstr *name;
    velo_list_i64 *params;
    int64_t has_ret;
    struct ocpass_ast___M___Type *ret_type;
    velo_list_i64 *body;
    velo_cgstr *doc;
    int64_t is_async;
    int64_t has_body;
    int64_t is_generator;
    velo_list_i64 *metas;
    velo_list_i64 *type_params;
};



static void ocpass__types(velo_arena_t *velo__arena, velo_error_code_t *velo__err, velo_list_i64 *ts, velo_list_i64 *out);
static void velo_lld__types(velo_arena_t *velo__arena, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, velo_list_i64 *ts, velo_list_i64 *out);
static void ocpass__type(velo_arena_t *velo__arena, velo_error_code_t *velo__err, struct ocpass_ast___M___Type *t, velo_list_i64 *out);
static void velo_lld__type(velo_arena_t *velo__arena, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, struct ocpass_ast___M___Type *t, velo_list_i64 *out);
static void ocpass__exprs(velo_arena_t *velo__arena, velo_error_code_t *velo__err, velo_list_i64 *es, velo_list_i64 *out);
static void velo_lld__exprs(velo_arena_t *velo__arena, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, velo_list_i64 *es, velo_list_i64 *out);
static void ocpass__kwargs(velo_arena_t *velo__arena, velo_error_code_t *velo__err, velo_list_i64 *ks, velo_list_i64 *out);
static void velo_lld__kwargs(velo_arena_t *velo__arena, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, velo_list_i64 *ks, velo_list_i64 *out);
static void ocpass__expr(velo_arena_t *velo__arena, velo_error_code_t *velo__err, velo_cgproto e, velo_list_i64 *out);
static void velo_lld__expr(velo_arena_t *velo__arena, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, velo_cgproto e, velo_list_i64 *out);
static void ocpass__pattern(velo_arena_t *velo__arena, velo_error_code_t *velo__err, struct ocpass_ast___M___Pattern *p, velo_list_i64 *out);
static void velo_lld__pattern(velo_arena_t *velo__arena, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, struct ocpass_ast___M___Pattern *p, velo_list_i64 *out);
static void ocpass__stmts(velo_arena_t *velo__arena, velo_error_code_t *velo__err, velo_list_i64 *ss, velo_list_i64 *out);
static void velo_lld__stmts(velo_arena_t *velo__arena, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, velo_list_i64 *ss, velo_list_i64 *out);
static void ocpass__stmt(velo_arena_t *velo__arena, velo_error_code_t *velo__err, velo_cgproto s, velo_list_i64 *out);
static void velo_lld__stmt(velo_arena_t *velo__arena, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, velo_cgproto s, velo_list_i64 *out);
velo_list_i64 *ocpass_collect(velo_arena_t *velo__arena, velo_error_code_t *velo__err, struct ocpass_ast___M___TaskDecl *t);
static const velo_cg_site_t *velo_cg_fault_site(int32_t velo__i);

/* Walk every Type in ts. */
static void 
velo_llb__types(velo_arena_t *velo__arena, velo_arena_t *velo__ll, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, velo_list_i64 *ts, velo_list_i64 *out)
{
    (void)velo__arena;
    (void)velo__ll;
    (void)velo__dst1;
    if (*velo__err != VELO_SUCCESS) {
        return;
    }
    struct ocpass_ast___M___Type *t = NULL;
    if (*velo__err == VELO_SUCCESS) {
        {
            velo_list_i64 *t___I___lst = ts;
            velo_arena_mark_t velo__amark0 = velo_arena_mark(velo__arena);
            velo_arena_mark_t velo__amark0_cf = velo__amark0;
            (void)velo__amark0_cf;
            for (int64_t t___I___k = 0; *velo__err == VELO_SUCCESS && t___I___k < t___I___lst->velo__len; t___I___k += 1) {
                t = (struct ocpass_ast___M___Type *)t___I___lst->velo__items[t___I___k];
                if (*velo__err == VELO_SUCCESS) {
                    (void)(velo_lld__type(velo__arena, velo__dst1, velo__err, t, out));
                }
                if (*velo__err != VELO_SUCCESS) {
                    velo_cgsite(2);
                    return;
                }
                velo_arena_rewind(velo__arena, velo__amark0);
            }
        }
    }
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(1);
        return;
    }
    return;
}

static void 
velo_lld__types(velo_arena_t *velo__arena, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, velo_list_i64 *ts, velo_list_i64 *out)
{
    velo_arena_t velo__llr;
    velo_arena_borrow_spare(&velo__llr, velo__arena);
    velo_llb__types(velo__arena, &velo__llr, velo__dst1 != NULL ? velo__dst1 : &velo__llr, velo__err, ts, out);
    velo_arena_adopt(velo__arena, &velo__llr);
}

static void 
ocpass__types(velo_arena_t *velo__arena, velo_error_code_t *velo__err, velo_list_i64 *ts, velo_list_i64 *out)
{
    velo_lld__types(velo__arena, NULL, velo__err, ts, out);
}

/* Walk a Type annotation: its arguments, extents, error set, module
 * qualifier and function return.
 */
static void 
velo_llb__type(velo_arena_t *velo__arena, velo_arena_t *velo__ll, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, struct ocpass_ast___M___Type *t, velo_list_i64 *out)
{
    (void)velo__arena;
    (void)velo__ll;
    (void)velo__dst1;
    if (*velo__err != VELO_SUCCESS) {
        return;
    }
    if (*velo__err == VELO_SUCCESS) {
        if (velo_cghead((t == NULL), velo__err, 3)) {
            return;
        }
    }
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(3);
        return;
    }
    if (*velo__err == VELO_SUCCESS) {
        (void)(velo_lld__types(velo__arena, velo__dst1, velo__err, (t != NULL ? (t)->args : (velo_cgfault_kind(velo__err, VELO_LANG_FAULT_NONE_FIELD_GET), &velo_cg_oom_list)), out));
    }
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(5);
        return;
    }
    if (*velo__err == VELO_SUCCESS) {
        (void)(velo_lld__exprs(velo__arena, velo__dst1, velo__err, (t != NULL ? (t)->extents : (velo_cgfault_kind(velo__err, VELO_LANG_FAULT_NONE_FIELD_GET), &velo_cg_oom_list)), out));
    }
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(6);
        return;
    }
    if (*velo__err == VELO_SUCCESS) {
        (void)(velo_lld__types(velo__arena, velo__dst1, velo__err, (t != NULL ? (t)->errors : (velo_cgfault_kind(velo__err, VELO_LANG_FAULT_NONE_FIELD_GET), &velo_cg_oom_list)), out));
    }
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(7);
        return;
    }
    if (*velo__err == VELO_SUCCESS) {
        (void)(velo_lld__types(velo__arena, velo__dst1, velo__err, (t != NULL ? (t)->qualifier : (velo_cgfault_kind(velo__err, VELO_LANG_FAULT_NONE_FIELD_GET), &velo_cg_oom_list)), out));
    }
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(8);
        return;
    }
    if (*velo__err == VELO_SUCCESS) {
        (void)(velo_lld__types(velo__arena, velo__dst1, velo__err, (t != NULL ? (t)->func_ret : (velo_cgfault_kind(velo__err, VELO_LANG_FAULT_NONE_FIELD_GET), &velo_cg_oom_list)), out));
    }
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(9);
        return;
    }
    return;
}

static void 
velo_lld__type(velo_arena_t *velo__arena, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, struct ocpass_ast___M___Type *t, velo_list_i64 *out)
{
    velo_arena_t velo__llr;
    velo_arena_borrow_spare(&velo__llr, velo__arena);
    velo_llb__type(velo__arena, &velo__llr, velo__dst1 != NULL ? velo__dst1 : &velo__llr, velo__err, t, out);
    velo_arena_adopt(velo__arena, &velo__llr);
}

static void 
ocpass__type(velo_arena_t *velo__arena, velo_error_code_t *velo__err, struct ocpass_ast___M___Type *t, velo_list_i64 *out)
{
    velo_lld__type(velo__arena, NULL, velo__err, t, out);
}

/* Walk every Expr in es. */
static void 
velo_llb__exprs(velo_arena_t *velo__arena, velo_arena_t *velo__ll, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, velo_list_i64 *es, velo_list_i64 *out)
{
    (void)velo__arena;
    (void)velo__ll;
    (void)velo__dst1;
    if (*velo__err != VELO_SUCCESS) {
        return;
    }
    velo_cgproto e = (velo_cgproto){VELO_CGPROTO_NONE_TAG, NULL};
    if (*velo__err == VELO_SUCCESS) {
        {
            velo_list_i64 *e___I___lst = es;
            velo_arena_mark_t velo__amark1 = velo_arena_mark(velo__arena);
            velo_arena_mark_t velo__amark1_cf = velo__amark1;
            (void)velo__amark1_cf;
            for (int64_t e___I___k = 0; *velo__err == VELO_SUCCESS && e___I___k < e___I___lst->velo__len; e___I___k += 1) {
                e = velo_cgproto_slot_get(e___I___lst->velo__items[e___I___k]);
                if (*velo__err == VELO_SUCCESS) {
                    (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, e, out));
                }
                if (*velo__err != VELO_SUCCESS) {
                    velo_cgsite(11);
                    return;
                }
                velo_arena_rewind(velo__arena, velo__amark1);
            }
        }
    }
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(10);
        return;
    }
    return;
}

static void 
velo_lld__exprs(velo_arena_t *velo__arena, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, velo_list_i64 *es, velo_list_i64 *out)
{
    velo_arena_t velo__llr;
    velo_arena_borrow_spare(&velo__llr, velo__arena);
    velo_llb__exprs(velo__arena, &velo__llr, velo__dst1 != NULL ? velo__dst1 : &velo__llr, velo__err, es, out);
    velo_arena_adopt(velo__arena, &velo__llr);
}

static void 
ocpass__exprs(velo_arena_t *velo__arena, velo_error_code_t *velo__err, velo_list_i64 *es, velo_list_i64 *out)
{
    velo_lld__exprs(velo__arena, NULL, velo__err, es, out);
}

/* Walk every keyword argument's value. */
static void 
velo_llb__kwargs(velo_arena_t *velo__arena, velo_arena_t *velo__ll, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, velo_list_i64 *ks, velo_list_i64 *out)
{
    (void)velo__arena;
    (void)velo__ll;
    (void)velo__dst1;
    if (*velo__err != VELO_SUCCESS) {
        return;
    }
    struct ocpass_ast___M___KwArg *k = NULL;
    if (*velo__err == VELO_SUCCESS) {
        {
            velo_list_i64 *k___I___lst = ks;
            velo_arena_mark_t velo__amark2 = velo_arena_mark(velo__arena);
            velo_arena_mark_t velo__amark2_cf = velo__amark2;
            (void)velo__amark2_cf;
            for (int64_t k___I___k = 0; *velo__err == VELO_SUCCESS && k___I___k < k___I___lst->velo__len; k___I___k += 1) {
                k = (struct ocpass_ast___M___KwArg *)k___I___lst->velo__items[k___I___k];
                if (*velo__err == VELO_SUCCESS) {
                    (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, (k != NULL ? (k)->value : (velo_cgfault_kind(velo__err, VELO_LANG_FAULT_NONE_FIELD_GET), (velo_cgproto){VELO_CGPROTO_NONE_TAG, NULL})), out));
                }
                if (*velo__err != VELO_SUCCESS) {
                    velo_cgsite(13);
                    return;
                }
                velo_arena_rewind(velo__arena, velo__amark2);
            }
        }
    }
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(12);
        return;
    }
    return;
}

static void 
velo_lld__kwargs(velo_arena_t *velo__arena, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, velo_list_i64 *ks, velo_list_i64 *out)
{
    velo_arena_t velo__llr;
    velo_arena_borrow_spare(&velo__llr, velo__arena);
    velo_llb__kwargs(velo__arena, &velo__llr, velo__dst1 != NULL ? velo__dst1 : &velo__llr, velo__err, ks, out);
    velo_arena_adopt(velo__arena, &velo__llr);
}

static void 
ocpass__kwargs(velo_arena_t *velo__arena, velo_error_code_t *velo__err, velo_list_i64 *ks, velo_list_i64 *out)
{
    velo_lld__kwargs(velo__arena, NULL, velo__err, ks, out);
}

/* Walk one expression; a leaf (Ident, a literal) holds no Opaque. The
 * captures reuse a few names, each always bound to ONE type (the native
 * match lowering binds one C variable per capture name, at most 16).
 */
static void 
velo_llb__expr(velo_arena_t *velo__arena, velo_arena_t *velo__ll, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, velo_cgproto e, velo_list_i64 *out)
{
    (void)velo__arena;
    (void)velo__ll;
    (void)velo__dst1;
    if (*velo__err != VELO_SUCCESS) {
        return;
    }
    int64_t h = 0;
    velo_cgproto a = (velo_cgproto){VELO_CGPROTO_NONE_TAG, NULL};
    velo_cgproto b = (velo_cgproto){VELO_CGPROTO_NONE_TAG, NULL};
    velo_list_i64 *xs = NULL;
    velo_list_i64 *ks = NULL;
    velo_list_i64 *ys = NULL;
    velo_cgproto c = (velo_cgproto){VELO_CGPROTO_NONE_TAG, NULL};
    velo_cgproto d = (velo_cgproto){VELO_CGPROTO_NONE_TAG, NULL};
    if (*velo__err == VELO_SUCCESS) {
        {
            velo_cgproto velo__match0 = e;
            (void)velo__match0;
            {
                if (velo__match0.velo__obj != NULL && velo__match0.velo__tag == 25) {
                    h = ((struct ocpass_ast___M___Opaque *)velo__match0.velo__obj)->handle;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_cglist_i64_append(velo__dst1, out, h));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(15);
                            return;
                        }
                        goto velo__match0_end;
                }
            }
            {
                if (velo__match0.velo__obj != NULL && velo__match0.velo__tag == 11) {
                    a = ((struct ocpass_ast___M___Binary *)velo__match0.velo__obj)->lhs;
                    b = ((struct ocpass_ast___M___Binary *)velo__match0.velo__obj)->rhs;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(16);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, b, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(17);
                            return;
                        }
                        goto velo__match0_end;
                }
            }
            {
                if (velo__match0.velo__obj != NULL && velo__match0.velo__tag == 12) {
                    a = ((struct ocpass_ast___M___Unary *)velo__match0.velo__obj)->operand;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(18);
                            return;
                        }
                        goto velo__match0_end;
                }
            }
            {
                if (velo__match0.velo__obj != NULL && velo__match0.velo__tag == 14) {
                    a = ((struct ocpass_ast___M___Call *)velo__match0.velo__obj)->callee;
                    xs = ((struct ocpass_ast___M___Call *)velo__match0.velo__obj)->args;
                    ks = ((struct ocpass_ast___M___Call *)velo__match0.velo__obj)->kwargs;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(19);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__exprs(velo__arena, velo__dst1, velo__err, xs, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(20);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__kwargs(velo__arena, velo__dst1, velo__err, ks, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(21);
                            return;
                        }
                        goto velo__match0_end;
                }
            }
            {
                if (velo__match0.velo__obj != NULL && velo__match0.velo__tag == 15) {
                    a = ((struct ocpass_ast___M___Attr *)velo__match0.velo__obj)->base;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(22);
                            return;
                        }
                        goto velo__match0_end;
                }
            }
            {
                if (velo__match0.velo__obj != NULL && velo__match0.velo__tag == 16) {
                    a = ((struct ocpass_ast___M___Index *)velo__match0.velo__obj)->base;
                    b = ((struct ocpass_ast___M___Index *)velo__match0.velo__obj)->index;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(23);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, b, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(24);
                            return;
                        }
                        goto velo__match0_end;
                }
            }
            {
                if (velo__match0.velo__obj != NULL && velo__match0.velo__tag == 17) {
                    a = ((struct ocpass_ast___M___MultiIndex *)velo__match0.velo__obj)->base;
                    xs = ((struct ocpass_ast___M___MultiIndex *)velo__match0.velo__obj)->indices;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(25);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__exprs(velo__arena, velo__dst1, velo__err, xs, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(26);
                            return;
                        }
                        goto velo__match0_end;
                }
            }
            {
                if (velo__match0.velo__obj != NULL && velo__match0.velo__tag == 18) {
                    a = ((struct ocpass_ast___M___Propagate *)velo__match0.velo__obj)->value;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(27);
                            return;
                        }
                        goto velo__match0_end;
                }
            }
            {
                if (velo__match0.velo__obj != NULL && velo__match0.velo__tag == 19) {
                    xs = ((struct ocpass_ast___M___ListLit *)velo__match0.velo__obj)->elements;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__exprs(velo__arena, velo__dst1, velo__err, xs, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(28);
                            return;
                        }
                        goto velo__match0_end;
                }
            }
            {
                if (velo__match0.velo__obj != NULL && velo__match0.velo__tag == 20) {
                    xs = ((struct ocpass_ast___M___TupleLit *)velo__match0.velo__obj)->elements;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__exprs(velo__arena, velo__dst1, velo__err, xs, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(29);
                            return;
                        }
                        goto velo__match0_end;
                }
            }
            {
                if (velo__match0.velo__obj != NULL && velo__match0.velo__tag == 21) {
                    xs = ((struct ocpass_ast___M___SetLit *)velo__match0.velo__obj)->elements;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__exprs(velo__arena, velo__dst1, velo__err, xs, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(30);
                            return;
                        }
                        goto velo__match0_end;
                }
            }
            {
                if (velo__match0.velo__obj != NULL && velo__match0.velo__tag == 22) {
                    xs = ((struct ocpass_ast___M___DictLit *)velo__match0.velo__obj)->keys;
                    ys = ((struct ocpass_ast___M___DictLit *)velo__match0.velo__obj)->values;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__exprs(velo__arena, velo__dst1, velo__err, xs, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(31);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__exprs(velo__arena, velo__dst1, velo__err, ys, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(32);
                            return;
                        }
                        goto velo__match0_end;
                }
            }
            {
                if (velo__match0.velo__obj != NULL && velo__match0.velo__tag == 23) {
                    a = ((struct ocpass_ast___M___Cond *)velo__match0.velo__obj)->cond;
                    b = ((struct ocpass_ast___M___Cond *)velo__match0.velo__obj)->then_expr;
                    c = ((struct ocpass_ast___M___Cond *)velo__match0.velo__obj)->else_expr;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(33);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, b, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(34);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, c, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(35);
                            return;
                        }
                        goto velo__match0_end;
                }
            }
            {
                if (velo__match0.velo__obj != NULL && velo__match0.velo__tag == 24) {
                    a = ((struct ocpass_ast___M___Slice *)velo__match0.velo__obj)->base;
                    b = ((struct ocpass_ast___M___Slice *)velo__match0.velo__obj)->start;
                    c = ((struct ocpass_ast___M___Slice *)velo__match0.velo__obj)->stop;
                    d = ((struct ocpass_ast___M___Slice *)velo__match0.velo__obj)->step;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(36);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, b, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(37);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, c, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(38);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, d, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(39);
                            return;
                        }
                        goto velo__match0_end;
                }
            }
            velo__match0_end:;
        }
    }
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(14);
        return;
    }
    return;
}

static void 
velo_lld__expr(velo_arena_t *velo__arena, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, velo_cgproto e, velo_list_i64 *out)
{
    velo_arena_t velo__llr;
    velo_arena_borrow_spare(&velo__llr, velo__arena);
    velo_llb__expr(velo__arena, &velo__llr, velo__dst1 != NULL ? velo__dst1 : &velo__llr, velo__err, e, out);
    velo_arena_adopt(velo__arena, &velo__llr);
}

static void 
ocpass__expr(velo_arena_t *velo__arena, velo_error_code_t *velo__err, velo_cgproto e, velo_list_i64 *out)
{
    velo_lld__expr(velo__arena, NULL, velo__err, e, out);
}

/* Walk a match pattern: its literal and every sub-pattern. */
static void 
velo_llb__pattern(velo_arena_t *velo__arena, velo_arena_t *velo__ll, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, struct ocpass_ast___M___Pattern *p, velo_list_i64 *out)
{
    (void)velo__arena;
    (void)velo__ll;
    (void)velo__dst1;
    if (*velo__err != VELO_SUCCESS) {
        return;
    }
    struct ocpass_ast___M___Pattern *sp = NULL;
    if (*velo__err == VELO_SUCCESS) {
        (void)(velo_lld__exprs(velo__arena, velo__dst1, velo__err, (p != NULL ? (p)->literal : (velo_cgfault_kind(velo__err, VELO_LANG_FAULT_NONE_FIELD_GET), &velo_cg_oom_list)), out));
    }
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(40);
        return;
    }
    if (*velo__err == VELO_SUCCESS) {
        {
            velo_list_i64 *sp___I___lst = (p != NULL ? (p)->subpatterns : (velo_cgfault_kind(velo__err, VELO_LANG_FAULT_NONE_FIELD_GET), &velo_cg_oom_list));
            velo_arena_mark_t velo__amark3 = velo_arena_mark(velo__arena);
            velo_arena_mark_t velo__amark3_cf = velo__amark3;
            (void)velo__amark3_cf;
            for (int64_t sp___I___k = 0; *velo__err == VELO_SUCCESS && sp___I___k < sp___I___lst->velo__len; sp___I___k += 1) {
                sp = (struct ocpass_ast___M___Pattern *)sp___I___lst->velo__items[sp___I___k];
                if (*velo__err == VELO_SUCCESS) {
                    (void)(velo_lld__pattern(velo__arena, velo__dst1, velo__err, sp, out));
                }
                if (*velo__err != VELO_SUCCESS) {
                    velo_cgsite(42);
                    return;
                }
                velo_arena_rewind(velo__arena, velo__amark3);
            }
        }
    }
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(41);
        return;
    }
    return;
}

static void 
velo_lld__pattern(velo_arena_t *velo__arena, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, struct ocpass_ast___M___Pattern *p, velo_list_i64 *out)
{
    velo_arena_t velo__llr;
    velo_arena_borrow_spare(&velo__llr, velo__arena);
    velo_llb__pattern(velo__arena, &velo__llr, velo__dst1 != NULL ? velo__dst1 : &velo__llr, velo__err, p, out);
    velo_arena_adopt(velo__arena, &velo__llr);
}

static void 
ocpass__pattern(velo_arena_t *velo__arena, velo_error_code_t *velo__err, struct ocpass_ast___M___Pattern *p, velo_list_i64 *out)
{
    velo_lld__pattern(velo__arena, NULL, velo__err, p, out);
}

/* Walk every Stmt in ss. */
static void 
velo_llb__stmts(velo_arena_t *velo__arena, velo_arena_t *velo__ll, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, velo_list_i64 *ss, velo_list_i64 *out)
{
    (void)velo__arena;
    (void)velo__ll;
    (void)velo__dst1;
    if (*velo__err != VELO_SUCCESS) {
        return;
    }
    velo_cgproto s = (velo_cgproto){VELO_CGPROTO_NONE_TAG, NULL};
    if (*velo__err == VELO_SUCCESS) {
        {
            velo_list_i64 *s___I___lst = ss;
            velo_arena_mark_t velo__amark4 = velo_arena_mark(velo__arena);
            velo_arena_mark_t velo__amark4_cf = velo__amark4;
            (void)velo__amark4_cf;
            for (int64_t s___I___k = 0; *velo__err == VELO_SUCCESS && s___I___k < s___I___lst->velo__len; s___I___k += 1) {
                s = velo_cgproto_slot_get(s___I___lst->velo__items[s___I___k]);
                if (*velo__err == VELO_SUCCESS) {
                    (void)(velo_lld__stmt(velo__arena, velo__dst1, velo__err, s, out));
                }
                if (*velo__err != VELO_SUCCESS) {
                    velo_cgsite(44);
                    return;
                }
                velo_arena_rewind(velo__arena, velo__amark4);
            }
        }
    }
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(43);
        return;
    }
    return;
}

static void 
velo_lld__stmts(velo_arena_t *velo__arena, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, velo_list_i64 *ss, velo_list_i64 *out)
{
    velo_arena_t velo__llr;
    velo_arena_borrow_spare(&velo__llr, velo__arena);
    velo_llb__stmts(velo__arena, &velo__llr, velo__dst1 != NULL ? velo__dst1 : &velo__llr, velo__err, ss, out);
    velo_arena_adopt(velo__arena, &velo__llr);
}

static void 
ocpass__stmts(velo_arena_t *velo__arena, velo_error_code_t *velo__err, velo_list_i64 *ss, velo_list_i64 *out)
{
    velo_lld__stmts(velo__arena, NULL, velo__err, ss, out);
}

/* Walk one statement: its expressions, annotations and nested bodies
 * (the same capture-name discipline as _expr).
 */
static void 
velo_llb__stmt(velo_arena_t *velo__arena, velo_arena_t *velo__ll, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, velo_cgproto s, velo_list_i64 *out)
{
    (void)velo__arena;
    (void)velo__ll;
    (void)velo__dst1;
    if (*velo__err != VELO_SUCCESS) {
        return;
    }
    int64_t h = 0;
    struct ocpass_ast___M___Type *t = NULL;
    velo_cgproto a = (velo_cgproto){VELO_CGPROTO_NONE_TAG, NULL};
    velo_cgproto b = (velo_cgproto){VELO_CGPROTO_NONE_TAG, NULL};
    velo_list_i64 *body = NULL;
    velo_list_i64 *alt = NULL;
    velo_list_i64 *arms = NULL;
    struct ocpass_ast___M___MatchArm *arm = NULL;
    if (*velo__err == VELO_SUCCESS) {
        {
            velo_cgproto velo__match1 = s;
            (void)velo__match1;
            {
                if (velo__match1.velo__obj != NULL && velo__match1.velo__tag == 25) {
                    h = ((struct ocpass_ast___M___Opaque *)velo__match1.velo__obj)->handle;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_cglist_i64_append(velo__dst1, out, h));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(46);
                            return;
                        }
                        goto velo__match1_end;
                }
            }
            {
                if (velo__match1.velo__obj != NULL && velo__match1.velo__tag == 26) {
                    t = ((struct ocpass_ast___M___Let *)velo__match1.velo__obj)->type_ann;
                    a = ((struct ocpass_ast___M___Let *)velo__match1.velo__obj)->init;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__type(velo__arena, velo__dst1, velo__err, t, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(47);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(48);
                            return;
                        }
                        goto velo__match1_end;
                }
            }
            {
                if (velo__match1.velo__obj != NULL && velo__match1.velo__tag == 27) {
                    a = ((struct ocpass_ast___M___Assign *)velo__match1.velo__obj)->target;
                    b = ((struct ocpass_ast___M___Assign *)velo__match1.velo__obj)->value;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(49);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, b, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(50);
                            return;
                        }
                        goto velo__match1_end;
                }
            }
            {
                if (velo__match1.velo__obj != NULL && velo__match1.velo__tag == 28) {
                    a = ((struct ocpass_ast___M___ExprStmt *)velo__match1.velo__obj)->value;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(51);
                            return;
                        }
                        goto velo__match1_end;
                }
            }
            {
                if (velo__match1.velo__obj != NULL && velo__match1.velo__tag == 29) {
                    a = ((struct ocpass_ast___M___Return *)velo__match1.velo__obj)->value;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(52);
                            return;
                        }
                        goto velo__match1_end;
                }
            }
            {
                if (velo__match1.velo__obj != NULL && velo__match1.velo__tag == 30) {
                    a = ((struct ocpass_ast___M___Fail *)velo__match1.velo__obj)->value;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(53);
                            return;
                        }
                        goto velo__match1_end;
                }
            }
            {
                if (velo__match1.velo__obj != NULL && velo__match1.velo__tag == 31) {
                    a = ((struct ocpass_ast___M___If *)velo__match1.velo__obj)->cond;
                    body = ((struct ocpass_ast___M___If *)velo__match1.velo__obj)->then_body;
                    alt = ((struct ocpass_ast___M___If *)velo__match1.velo__obj)->else_body;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(54);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__stmts(velo__arena, velo__dst1, velo__err, body, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(55);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__stmts(velo__arena, velo__dst1, velo__err, alt, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(56);
                            return;
                        }
                        goto velo__match1_end;
                }
            }
            {
                if (velo__match1.velo__obj != NULL && velo__match1.velo__tag == 32) {
                    a = ((struct ocpass_ast___M___While *)velo__match1.velo__obj)->cond;
                    body = ((struct ocpass_ast___M___While *)velo__match1.velo__obj)->body;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(57);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__stmts(velo__arena, velo__dst1, velo__err, body, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(58);
                            return;
                        }
                        goto velo__match1_end;
                }
            }
            {
                if (velo__match1.velo__obj != NULL && velo__match1.velo__tag == 33) {
                    t = ((struct ocpass_ast___M___For *)velo__match1.velo__obj)->var_type;
                    a = ((struct ocpass_ast___M___For *)velo__match1.velo__obj)->iterable;
                    body = ((struct ocpass_ast___M___For *)velo__match1.velo__obj)->body;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__type(velo__arena, velo__dst1, velo__err, t, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(59);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(60);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__stmts(velo__arena, velo__dst1, velo__err, body, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(61);
                            return;
                        }
                        goto velo__match1_end;
                }
            }
            {
                if (velo__match1.velo__obj != NULL && velo__match1.velo__tag == 34) {
                    body = ((struct ocpass_ast___M___Block *)velo__match1.velo__obj)->body;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__stmts(velo__arena, velo__dst1, velo__err, body, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(62);
                            return;
                        }
                        goto velo__match1_end;
                }
            }
            {
                if (velo__match1.velo__obj != NULL && velo__match1.velo__tag == 38) {
                    a = ((struct ocpass_ast___M___Sleep *)velo__match1.velo__obj)->duration;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(63);
                            return;
                        }
                        goto velo__match1_end;
                }
            }
            {
                if (velo__match1.velo__obj != NULL && velo__match1.velo__tag == 39) {
                    body = ((struct ocpass_ast___M___Defer *)velo__match1.velo__obj)->body;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__stmts(velo__arena, velo__dst1, velo__err, body, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(64);
                            return;
                        }
                        goto velo__match1_end;
                }
            }
            {
                if (velo__match1.velo__obj != NULL && velo__match1.velo__tag == 40) {
                    a = ((struct ocpass_ast___M___With *)velo__match1.velo__obj)->deadline;
                    b = ((struct ocpass_ast___M___With *)velo__match1.velo__obj)->isolate;
                    body = ((struct ocpass_ast___M___With *)velo__match1.velo__obj)->body;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(65);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, b, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(66);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__stmts(velo__arena, velo__dst1, velo__err, body, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(67);
                            return;
                        }
                        goto velo__match1_end;
                }
            }
            {
                if (velo__match1.velo__obj != NULL && velo__match1.velo__tag == 43) {
                    a = ((struct ocpass_ast___M___Match *)velo__match1.velo__obj)->subject;
                    arms = ((struct ocpass_ast___M___Match *)velo__match1.velo__obj)->arms;
                        if (*velo__err == VELO_SUCCESS) {
                            (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, a, out));
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(68);
                            return;
                        }
                        if (*velo__err == VELO_SUCCESS) {
                            {
                                velo_list_i64 *arm___I___lst = arms;
                                velo_arena_mark_t velo__amark5 = velo_arena_mark(velo__arena);
                                velo_arena_mark_t velo__amark5_cf = velo__amark5;
                                (void)velo__amark5_cf;
                                for (int64_t arm___I___k = 0; *velo__err == VELO_SUCCESS && arm___I___k < arm___I___lst->velo__len; arm___I___k += 1) {
                                    arm = (struct ocpass_ast___M___MatchArm *)arm___I___lst->velo__items[arm___I___k];
                                    if (*velo__err == VELO_SUCCESS) {
                                        (void)(velo_lld__pattern(velo__arena, velo__dst1, velo__err, (arm != NULL ? (arm)->pattern : (velo_cgfault_kind(velo__err, VELO_LANG_FAULT_NONE_FIELD_GET), (struct ocpass_ast___M___Pattern *)0)), out));
                                    }
                                    if (*velo__err != VELO_SUCCESS) {
                                        velo_cgsite(70);
                                        return;
                                    }
                                    if (*velo__err == VELO_SUCCESS) {
                                        (void)(velo_lld__expr(velo__arena, velo__dst1, velo__err, (arm != NULL ? (arm)->guard : (velo_cgfault_kind(velo__err, VELO_LANG_FAULT_NONE_FIELD_GET), (velo_cgproto){VELO_CGPROTO_NONE_TAG, NULL})), out));
                                    }
                                    if (*velo__err != VELO_SUCCESS) {
                                        velo_cgsite(71);
                                        return;
                                    }
                                    if (*velo__err == VELO_SUCCESS) {
                                        (void)(velo_lld__stmts(velo__arena, velo__dst1, velo__err, (arm != NULL ? (arm)->body : (velo_cgfault_kind(velo__err, VELO_LANG_FAULT_NONE_FIELD_GET), &velo_cg_oom_list)), out));
                                    }
                                    if (*velo__err != VELO_SUCCESS) {
                                        velo_cgsite(72);
                                        return;
                                    }
                                    velo_arena_rewind(velo__arena, velo__amark5);
                                }
                            }
                        }
                        if (*velo__err != VELO_SUCCESS) {
                            velo_cgsite(69);
                            return;
                        }
                        goto velo__match1_end;
                }
            }
            velo__match1_end:;
        }
    }
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(45);
        return;
    }
    return;
}

static void 
velo_lld__stmt(velo_arena_t *velo__arena, velo_arena_t *velo__dst1, velo_error_code_t *velo__err, velo_cgproto s, velo_list_i64 *out)
{
    velo_arena_t velo__llr;
    velo_arena_borrow_spare(&velo__llr, velo__arena);
    velo_llb__stmt(velo__arena, &velo__llr, velo__dst1 != NULL ? velo__dst1 : &velo__llr, velo__err, s, out);
    velo_arena_adopt(velo__arena, &velo__llr);
}

static void 
ocpass__stmt(velo_arena_t *velo__arena, velo_error_code_t *velo__err, velo_cgproto s, velo_list_i64 *out)
{
    velo_lld__stmt(velo__arena, NULL, velo__err, s, out);
}

/* Return the handle of every Opaque node in t -- its parameter and
 * return annotations, its decorators' arguments and its body -- in walk
 * order.
 */
velo_list_i64 *
ocpass_collect(velo_arena_t *velo__arena, velo_error_code_t *velo__err, struct ocpass_ast___M___TaskDecl *t)
{
    (void)velo__arena;
    if (*velo__err != VELO_SUCCESS) {
        return &velo_cg_oom_list;
    }
    velo_list_i64 *out = NULL;
    struct ocpass_ast___M___Param *p = NULL;
    struct ocpass_ast___M___Meta *m = NULL;
    if (*velo__err == VELO_SUCCESS) {
        out = velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0);
    }
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(73);
        return &velo_cg_oom_list;
    }
    if (*velo__err == VELO_SUCCESS) {
        {
            velo_list_i64 *p___I___lst = (t != NULL ? (t)->params : (velo_cgfault_kind(velo__err, VELO_LANG_FAULT_NONE_FIELD_GET), &velo_cg_oom_list));
            for (int64_t p___I___k = 0; *velo__err == VELO_SUCCESS && p___I___k < p___I___lst->velo__len; p___I___k += 1) {
                p = (struct ocpass_ast___M___Param *)p___I___lst->velo__items[p___I___k];
                if (*velo__err == VELO_SUCCESS) {
                    (void)(ocpass__type(velo__arena, velo__err, (p != NULL ? (p)->type_ann : (velo_cgfault_kind(velo__err, VELO_LANG_FAULT_NONE_FIELD_GET), (struct ocpass_ast___M___Type *)0)), out));
                }
                if (*velo__err != VELO_SUCCESS) {
                    velo_cgsite(75);
                    return &velo_cg_oom_list;
                }
            }
        }
    }
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(74);
        return &velo_cg_oom_list;
    }
    if (*velo__err == VELO_SUCCESS) {
        (void)(ocpass__type(velo__arena, velo__err, (t != NULL ? (t)->ret_type : (velo_cgfault_kind(velo__err, VELO_LANG_FAULT_NONE_FIELD_GET), (struct ocpass_ast___M___Type *)0)), out));
    }
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(76);
        return &velo_cg_oom_list;
    }
    if (*velo__err == VELO_SUCCESS) {
        {
            velo_list_i64 *m___I___lst = (t != NULL ? (t)->metas : (velo_cgfault_kind(velo__err, VELO_LANG_FAULT_NONE_FIELD_GET), &velo_cg_oom_list));
            for (int64_t m___I___k = 0; *velo__err == VELO_SUCCESS && m___I___k < m___I___lst->velo__len; m___I___k += 1) {
                m = (struct ocpass_ast___M___Meta *)m___I___lst->velo__items[m___I___k];
                if (*velo__err == VELO_SUCCESS) {
                    (void)(ocpass__exprs(velo__arena, velo__err, (m != NULL ? (m)->args : (velo_cgfault_kind(velo__err, VELO_LANG_FAULT_NONE_FIELD_GET), &velo_cg_oom_list)), out));
                }
                if (*velo__err != VELO_SUCCESS) {
                    velo_cgsite(78);
                    return &velo_cg_oom_list;
                }
                if (*velo__err == VELO_SUCCESS) {
                    (void)(ocpass__kwargs(velo__arena, velo__err, (m != NULL ? (m)->kwargs : (velo_cgfault_kind(velo__err, VELO_LANG_FAULT_NONE_FIELD_GET), &velo_cg_oom_list)), out));
                }
                if (*velo__err != VELO_SUCCESS) {
                    velo_cgsite(79);
                    return &velo_cg_oom_list;
                }
            }
        }
    }
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(77);
        return &velo_cg_oom_list;
    }
    if (*velo__err == VELO_SUCCESS) {
        (void)(ocpass__stmts(velo__arena, velo__err, (t != NULL ? (t)->body : (velo_cgfault_kind(velo__err, VELO_LANG_FAULT_NONE_FIELD_GET), &velo_cg_oom_list)), out));
    }
    if (*velo__err != VELO_SUCCESS) {
        velo_cgsite(80);
        return &velo_cg_oom_list;
    }
    return out;
}

/* Fault sites: where each runtime fault edge is in source (T2b).
 * Row 0 is "no position recorded". */
static const velo_cg_site_t velo__sites[] = {
    {NULL, 0, 0},
    {"opaque_census.velo", 38, 5},
    {"opaque_census.velo", 39, 9},
    {"opaque_census.velo", 44, 5},
    {"opaque_census.velo", 45, 9},
    {"opaque_census.velo", 46, 5},
    {"opaque_census.velo", 47, 5},
    {"opaque_census.velo", 48, 5},
    {"opaque_census.velo", 49, 5},
    {"opaque_census.velo", 50, 5},
    {"opaque_census.velo", 54, 5},
    {"opaque_census.velo", 55, 9},
    {"opaque_census.velo", 59, 5},
    {"opaque_census.velo", 60, 9},
    {"opaque_census.velo", 66, 5},
    {"opaque_census.velo", 68, 16},
    {"opaque_census.velo", 70, 13},
    {"opaque_census.velo", 71, 13},
    {"opaque_census.velo", 73, 13},
    {"opaque_census.velo", 75, 13},
    {"opaque_census.velo", 76, 13},
    {"opaque_census.velo", 77, 13},
    {"opaque_census.velo", 79, 13},
    {"opaque_census.velo", 81, 13},
    {"opaque_census.velo", 82, 13},
    {"opaque_census.velo", 84, 13},
    {"opaque_census.velo", 85, 13},
    {"opaque_census.velo", 87, 13},
    {"opaque_census.velo", 89, 13},
    {"opaque_census.velo", 91, 13},
    {"opaque_census.velo", 93, 13},
    {"opaque_census.velo", 95, 13},
    {"opaque_census.velo", 96, 13},
    {"opaque_census.velo", 98, 13},
    {"opaque_census.velo", 99, 13},
    {"opaque_census.velo", 100, 13},
    {"opaque_census.velo", 102, 13},
    {"opaque_census.velo", 103, 13},
    {"opaque_census.velo", 104, 13},
    {"opaque_census.velo", 105, 13},
    {"opaque_census.velo", 109, 5},
    {"opaque_census.velo", 110, 5},
    {"opaque_census.velo", 111, 9},
    {"opaque_census.velo", 115, 5},
    {"opaque_census.velo", 116, 9},
    {"opaque_census.velo", 121, 5},
    {"opaque_census.velo", 123, 16},
    {"opaque_census.velo", 125, 13},
    {"opaque_census.velo", 126, 13},
    {"opaque_census.velo", 128, 13},
    {"opaque_census.velo", 129, 13},
    {"opaque_census.velo", 131, 13},
    {"opaque_census.velo", 133, 13},
    {"opaque_census.velo", 135, 13},
    {"opaque_census.velo", 137, 13},
    {"opaque_census.velo", 138, 13},
    {"opaque_census.velo", 139, 13},
    {"opaque_census.velo", 141, 13},
    {"opaque_census.velo", 142, 13},
    {"opaque_census.velo", 144, 13},
    {"opaque_census.velo", 145, 13},
    {"opaque_census.velo", 146, 13},
    {"opaque_census.velo", 148, 13},
    {"opaque_census.velo", 150, 13},
    {"opaque_census.velo", 152, 13},
    {"opaque_census.velo", 154, 13},
    {"opaque_census.velo", 155, 13},
    {"opaque_census.velo", 156, 13},
    {"opaque_census.velo", 158, 13},
    {"opaque_census.velo", 159, 13},
    {"opaque_census.velo", 160, 17},
    {"opaque_census.velo", 161, 17},
    {"opaque_census.velo", 162, 17},
    {"opaque_census.velo", 169, 9},
    {"opaque_census.velo", 170, 5},
    {"opaque_census.velo", 171, 9},
    {"opaque_census.velo", 172, 5},
    {"opaque_census.velo", 173, 5},
    {"opaque_census.velo", 174, 9},
    {"opaque_census.velo", 175, 9},
    {"opaque_census.velo", 176, 5},
    {"opaque_census.velo", 177, 5},
};

static const velo_cg_site_t *velo_cg_fault_site(int32_t velo__i);
static const velo_cg_site_t *
velo_cg_fault_site(int32_t velo__i)
{
    if (velo__i < 0 ||
        (size_t)velo__i >=
            sizeof velo__sites / sizeof velo__sites[0]) {
        return &velo__sites[0];
    }
    return &velo__sites[velo__i];
}

/* The `@export` struct converters: mirror <-> internal,
 * map-threaded so sharing and cycles cross intact. See the generated header
 * for the mirrors and velo/lang/cgexport.h for the ownership contract. */
static velo_list_i64 *opaque_census_List_ast_Param___I___in(velo_arena_t *, struct opaque_census_List_ast_Param, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_List_ast_Param *)0)->items, struct opaque_census_ast_Param **: 1, default: 0),
               "List[ast_Param]: the C mirror's element type drifted from the unit's");
static velo_list_i64 *opaque_census_List_ast_Type___I___in(velo_arena_t *, struct opaque_census_List_ast_Type, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_List_ast_Type *)0)->items, struct opaque_census_ast_Type **: 1, default: 0),
               "List[ast_Type]: the C mirror's element type drifted from the unit's");
static velo_list_i64 *opaque_census_List_ast_Expr___I___in(velo_arena_t *, struct opaque_census_List_ast_Expr, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_List_ast_Expr *)0)->items, struct opaque_census_ast_Expr *: 1, default: 0),
               "List[ast_Expr]: the C mirror's element type drifted from the unit's");
static velo_list_i64 *opaque_census_List_ast_SourcePos___I___in(velo_arena_t *, struct opaque_census_List_ast_SourcePos, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_List_ast_SourcePos *)0)->items, struct opaque_census_ast_SourcePos **: 1, default: 0),
               "List[ast_SourcePos]: the C mirror's element type drifted from the unit's");
static velo_list_i64 *opaque_census_List_ast_KwArg___I___in(velo_arena_t *, struct opaque_census_List_ast_KwArg, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_List_ast_KwArg *)0)->items, struct opaque_census_ast_KwArg **: 1, default: 0),
               "List[ast_KwArg]: the C mirror's element type drifted from the unit's");
static velo_list_i64 *opaque_census_List_ast_Stmt___I___in(velo_arena_t *, struct opaque_census_List_ast_Stmt, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_List_ast_Stmt *)0)->items, struct opaque_census_ast_Stmt *: 1, default: 0),
               "List[ast_Stmt]: the C mirror's element type drifted from the unit's");
static velo_list_i64 *opaque_census_List_ast_MatchArm___I___in(velo_arena_t *, struct opaque_census_List_ast_MatchArm, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_List_ast_MatchArm *)0)->items, struct opaque_census_ast_MatchArm **: 1, default: 0),
               "List[ast_MatchArm]: the C mirror's element type drifted from the unit's");
static velo_list_i64 *opaque_census_List_ast_Pattern___I___in(velo_arena_t *, struct opaque_census_List_ast_Pattern, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_List_ast_Pattern *)0)->items, struct opaque_census_ast_Pattern **: 1, default: 0),
               "List[ast_Pattern]: the C mirror's element type drifted from the unit's");
static velo_list_i64 *opaque_census_List_ast_Meta___I___in(velo_arena_t *, struct opaque_census_List_ast_Meta, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_List_ast_Meta *)0)->items, struct opaque_census_ast_Meta **: 1, default: 0),
               "List[ast_Meta]: the C mirror's element type drifted from the unit's");
static velo_list_i64 *opaque_census_List_str___I___in(velo_arena_t *, struct opaque_census_List_str, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_List_str *)0)->items, velo_export_str_t *: 1, default: 0),
               "List[str]: the C mirror's element type drifted from the unit's");
static struct opaque_census_List_int opaque_census_List_int___I___out(velo_export_arena_t *, const velo_list_i64 *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_List_int *)0)->items, int64_t *: 1, default: 0),
               "List[int]: the C mirror's element type drifted from the unit's");
static velo_cgproto opaque_census_ast_Expr___I___in(velo_arena_t *, struct opaque_census_ast_Expr, velo_cgptrmap *, velo_error_code_t *);
_Static_assert((int)opaque_census_ast_Expr_Opaque == 23,
               "Expr: the C mirror's tag enum drifted from the sum's variants");
static velo_cgproto opaque_census_ast_Stmt___I___in(velo_arena_t *, struct opaque_census_ast_Stmt, velo_cgptrmap *, velo_error_code_t *);
_Static_assert((int)opaque_census_ast_Stmt_Opaque == 17,
               "Stmt: the C mirror's tag enum drifted from the sum's variants");
static struct ocpass_ast___M___SourcePos *opaque_census_ast_SourcePos___I___in(velo_arena_t *, const struct opaque_census_ast_SourcePos *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_SourcePos *)0)->line, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___SourcePos *)0)->line, int64_t: 1, default: 0),
               "SourcePos.line: the C mirror's field type drifted from the unit's");
_Static_assert(_Generic(((struct opaque_census_ast_SourcePos *)0)->col, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___SourcePos *)0)->col, int64_t: 1, default: 0),
               "SourcePos.col: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___Type *opaque_census_ast_Type___I___in(velo_arena_t *, const struct opaque_census_ast_Type *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_Type *)0)->is_func, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Type *)0)->is_func, int64_t: 1, default: 0),
               "Type.is_func: the C mirror's field type drifted from the unit's");
_Static_assert(_Generic(((struct opaque_census_ast_Type *)0)->is_shared, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Type *)0)->is_shared, int64_t: 1, default: 0),
               "Type.is_shared: the C mirror's field type drifted from the unit's");
_Static_assert(_Generic(((struct opaque_census_ast_Type *)0)->nullable, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Type *)0)->nullable, int64_t: 1, default: 0),
               "Type.nullable: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___Ident *opaque_census_ast_Ident___I___in(velo_arena_t *, const struct opaque_census_ast_Ident *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_Ident *)0)->builtin, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Ident *)0)->builtin, int64_t: 1, default: 0),
               "Ident.builtin: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___Int *opaque_census_ast_Int___I___in(velo_arena_t *, const struct opaque_census_ast_Int *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___Float *opaque_census_ast_Float___I___in(velo_arena_t *, const struct opaque_census_ast_Float *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___Str *opaque_census_ast_Str___I___in(velo_arena_t *, const struct opaque_census_ast_Str *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___Bool *opaque_census_ast_Bool___I___in(velo_arena_t *, const struct opaque_census_ast_Bool *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_Bool *)0)->value, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Bool *)0)->value, int64_t: 1, default: 0),
               "Bool.value: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___NoneLit *opaque_census_ast_NoneLit___I___in(velo_arena_t *, const struct opaque_census_ast_NoneLit *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___Char *opaque_census_ast_Char___I___in(velo_arena_t *, const struct opaque_census_ast_Char *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___Bytes *opaque_census_ast_Bytes___I___in(velo_arena_t *, const struct opaque_census_ast_Bytes *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___Duration *opaque_census_ast_Duration___I___in(velo_arena_t *, const struct opaque_census_ast_Duration *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___Binary *opaque_census_ast_Binary___I___in(velo_arena_t *, const struct opaque_census_ast_Binary *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_Binary *)0)->op, enum opaque_census_ast_BinOp: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Binary *)0)->op, enum ocpass_ast___M___BinOp: 1, default: 0),
               "Binary.op: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___Unary *opaque_census_ast_Unary___I___in(velo_arena_t *, const struct opaque_census_ast_Unary *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_Unary *)0)->op, enum opaque_census_ast_UnOp: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Unary *)0)->op, enum ocpass_ast___M___UnOp: 1, default: 0),
               "Unary.op: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___KwArg *opaque_census_ast_KwArg___I___in(velo_arena_t *, const struct opaque_census_ast_KwArg *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___Call *opaque_census_ast_Call___I___in(velo_arena_t *, const struct opaque_census_ast_Call *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___Attr *opaque_census_ast_Attr___I___in(velo_arena_t *, const struct opaque_census_ast_Attr *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___Index *opaque_census_ast_Index___I___in(velo_arena_t *, const struct opaque_census_ast_Index *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___MultiIndex *opaque_census_ast_MultiIndex___I___in(velo_arena_t *, const struct opaque_census_ast_MultiIndex *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___Propagate *opaque_census_ast_Propagate___I___in(velo_arena_t *, const struct opaque_census_ast_Propagate *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___ListLit *opaque_census_ast_ListLit___I___in(velo_arena_t *, const struct opaque_census_ast_ListLit *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___TupleLit *opaque_census_ast_TupleLit___I___in(velo_arena_t *, const struct opaque_census_ast_TupleLit *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___SetLit *opaque_census_ast_SetLit___I___in(velo_arena_t *, const struct opaque_census_ast_SetLit *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___DictLit *opaque_census_ast_DictLit___I___in(velo_arena_t *, const struct opaque_census_ast_DictLit *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___Cond *opaque_census_ast_Cond___I___in(velo_arena_t *, const struct opaque_census_ast_Cond *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___Slice *opaque_census_ast_Slice___I___in(velo_arena_t *, const struct opaque_census_ast_Slice *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_Slice *)0)->has_start, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Slice *)0)->has_start, int64_t: 1, default: 0),
               "Slice.has_start: the C mirror's field type drifted from the unit's");
_Static_assert(_Generic(((struct opaque_census_ast_Slice *)0)->has_stop, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Slice *)0)->has_stop, int64_t: 1, default: 0),
               "Slice.has_stop: the C mirror's field type drifted from the unit's");
_Static_assert(_Generic(((struct opaque_census_ast_Slice *)0)->has_step, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Slice *)0)->has_step, int64_t: 1, default: 0),
               "Slice.has_step: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___Opaque *opaque_census_ast_Opaque___I___in(velo_arena_t *, const struct opaque_census_ast_Opaque *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_Opaque *)0)->handle, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Opaque *)0)->handle, int64_t: 1, default: 0),
               "Opaque.handle: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___Let *opaque_census_ast_Let___I___in(velo_arena_t *, const struct opaque_census_ast_Let *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_Let *)0)->mutable, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Let *)0)->mutable, int64_t: 1, default: 0),
               "Let.mutable: the C mirror's field type drifted from the unit's");
_Static_assert(_Generic(((struct opaque_census_ast_Let *)0)->has_type, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Let *)0)->has_type, int64_t: 1, default: 0),
               "Let.has_type: the C mirror's field type drifted from the unit's");
_Static_assert(_Generic(((struct opaque_census_ast_Let *)0)->has_init, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Let *)0)->has_init, int64_t: 1, default: 0),
               "Let.has_init: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___Assign *opaque_census_ast_Assign___I___in(velo_arena_t *, const struct opaque_census_ast_Assign *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_Assign *)0)->op, enum opaque_census_ast_AssignOp: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Assign *)0)->op, enum ocpass_ast___M___AssignOp: 1, default: 0),
               "Assign.op: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___ExprStmt *opaque_census_ast_ExprStmt___I___in(velo_arena_t *, const struct opaque_census_ast_ExprStmt *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___Return *opaque_census_ast_Return___I___in(velo_arena_t *, const struct opaque_census_ast_Return *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_Return *)0)->has_value, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Return *)0)->has_value, int64_t: 1, default: 0),
               "Return.has_value: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___Fail *opaque_census_ast_Fail___I___in(velo_arena_t *, const struct opaque_census_ast_Fail *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___If *opaque_census_ast_If___I___in(velo_arena_t *, const struct opaque_census_ast_If *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___While *opaque_census_ast_While___I___in(velo_arena_t *, const struct opaque_census_ast_While *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_While *)0)->has_label, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___While *)0)->has_label, int64_t: 1, default: 0),
               "While.has_label: the C mirror's field type drifted from the unit's");
_Static_assert(_Generic(((struct opaque_census_ast_While *)0)->is_coop, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___While *)0)->is_coop, int64_t: 1, default: 0),
               "While.is_coop: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___For *opaque_census_ast_For___I___in(velo_arena_t *, const struct opaque_census_ast_For *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_For *)0)->has_type, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___For *)0)->has_type, int64_t: 1, default: 0),
               "For.has_type: the C mirror's field type drifted from the unit's");
_Static_assert(_Generic(((struct opaque_census_ast_For *)0)->has_label, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___For *)0)->has_label, int64_t: 1, default: 0),
               "For.has_label: the C mirror's field type drifted from the unit's");
_Static_assert(_Generic(((struct opaque_census_ast_For *)0)->is_coop, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___For *)0)->is_coop, int64_t: 1, default: 0),
               "For.is_coop: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___Block *opaque_census_ast_Block___I___in(velo_arena_t *, const struct opaque_census_ast_Block *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___Pass *opaque_census_ast_Pass___I___in(velo_arena_t *, const struct opaque_census_ast_Pass *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___Break *opaque_census_ast_Break___I___in(velo_arena_t *, const struct opaque_census_ast_Break *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_Break *)0)->has_label, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Break *)0)->has_label, int64_t: 1, default: 0),
               "Break.has_label: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___Continue *opaque_census_ast_Continue___I___in(velo_arena_t *, const struct opaque_census_ast_Continue *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_Continue *)0)->has_label, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Continue *)0)->has_label, int64_t: 1, default: 0),
               "Continue.has_label: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___Sleep *opaque_census_ast_Sleep___I___in(velo_arena_t *, const struct opaque_census_ast_Sleep *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___Defer *opaque_census_ast_Defer___I___in(velo_arena_t *, const struct opaque_census_ast_Defer *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_Defer *)0)->on_error_only, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Defer *)0)->on_error_only, int64_t: 1, default: 0),
               "Defer.on_error_only: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___With *opaque_census_ast_With___I___in(velo_arena_t *, const struct opaque_census_ast_With *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_With *)0)->has_deadline, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___With *)0)->has_deadline, int64_t: 1, default: 0),
               "With.has_deadline: the C mirror's field type drifted from the unit's");
_Static_assert(_Generic(((struct opaque_census_ast_With *)0)->has_isolate, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___With *)0)->has_isolate, int64_t: 1, default: 0),
               "With.has_isolate: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___Pattern *opaque_census_ast_Pattern___I___in(velo_arena_t *, const struct opaque_census_ast_Pattern *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_Pattern *)0)->kind, enum opaque_census_ast_PatKind: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Pattern *)0)->kind, enum ocpass_ast___M___PatKind: 1, default: 0),
               "Pattern.kind: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___MatchArm *opaque_census_ast_MatchArm___I___in(velo_arena_t *, const struct opaque_census_ast_MatchArm *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_MatchArm *)0)->has_guard, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___MatchArm *)0)->has_guard, int64_t: 1, default: 0),
               "MatchArm.has_guard: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___Match *opaque_census_ast_Match___I___in(velo_arena_t *, const struct opaque_census_ast_Match *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___Param *opaque_census_ast_Param___I___in(velo_arena_t *, const struct opaque_census_ast_Param *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_Param *)0)->mutable, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Param *)0)->mutable, int64_t: 1, default: 0),
               "Param.mutable: the C mirror's field type drifted from the unit's");
_Static_assert(_Generic(((struct opaque_census_ast_Param *)0)->keyword_only, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Param *)0)->keyword_only, int64_t: 1, default: 0),
               "Param.keyword_only: the C mirror's field type drifted from the unit's");
_Static_assert(_Generic(((struct opaque_census_ast_Param *)0)->has_default, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Param *)0)->has_default, int64_t: 1, default: 0),
               "Param.has_default: the C mirror's field type drifted from the unit's");
_Static_assert(_Generic(((struct opaque_census_ast_Param *)0)->is_vararg, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Param *)0)->is_vararg, int64_t: 1, default: 0),
               "Param.is_vararg: the C mirror's field type drifted from the unit's");
_Static_assert(_Generic(((struct opaque_census_ast_Param *)0)->has_type, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Param *)0)->has_type, int64_t: 1, default: 0),
               "Param.has_type: the C mirror's field type drifted from the unit's");
_Static_assert(_Generic(((struct opaque_census_ast_Param *)0)->positional_only, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___Param *)0)->positional_only, int64_t: 1, default: 0),
               "Param.positional_only: the C mirror's field type drifted from the unit's");
static struct ocpass_ast___M___Meta *opaque_census_ast_Meta___I___in(velo_arena_t *, const struct opaque_census_ast_Meta *, velo_cgptrmap *, velo_error_code_t *);
static struct ocpass_ast___M___TaskDecl *opaque_census_ast_TaskDecl___I___in(velo_arena_t *, const struct opaque_census_ast_TaskDecl *, velo_cgptrmap *, velo_error_code_t *);
_Static_assert(_Generic(((struct opaque_census_ast_TaskDecl *)0)->has_ret, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___TaskDecl *)0)->has_ret, int64_t: 1, default: 0),
               "TaskDecl.has_ret: the C mirror's field type drifted from the unit's");
_Static_assert(_Generic(((struct opaque_census_ast_TaskDecl *)0)->is_async, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___TaskDecl *)0)->is_async, int64_t: 1, default: 0),
               "TaskDecl.is_async: the C mirror's field type drifted from the unit's");
_Static_assert(_Generic(((struct opaque_census_ast_TaskDecl *)0)->has_body, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___TaskDecl *)0)->has_body, int64_t: 1, default: 0),
               "TaskDecl.has_body: the C mirror's field type drifted from the unit's");
_Static_assert(_Generic(((struct opaque_census_ast_TaskDecl *)0)->is_generator, int64_t: 1, default: 0) &&
                   _Generic(((struct ocpass_ast___M___TaskDecl *)0)->is_generator, int64_t: 1, default: 0),
               "TaskDecl.is_generator: the C mirror's field type drifted from the unit's");

_Static_assert((int64_t)opaque_census_ast_BinOp_ADD == (int64_t)ocpass_ast___M___BinOp___S___ADD,
               "BinOp.ADD: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_SUB == (int64_t)ocpass_ast___M___BinOp___S___SUB,
               "BinOp.SUB: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_MUL == (int64_t)ocpass_ast___M___BinOp___S___MUL,
               "BinOp.MUL: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_DIV == (int64_t)ocpass_ast___M___BinOp___S___DIV,
               "BinOp.DIV: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_FLOORDIV == (int64_t)ocpass_ast___M___BinOp___S___FLOORDIV,
               "BinOp.FLOORDIV: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_MOD == (int64_t)ocpass_ast___M___BinOp___S___MOD,
               "BinOp.MOD: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_POW == (int64_t)ocpass_ast___M___BinOp___S___POW,
               "BinOp.POW: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_SHL == (int64_t)ocpass_ast___M___BinOp___S___SHL,
               "BinOp.SHL: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_SHR == (int64_t)ocpass_ast___M___BinOp___S___SHR,
               "BinOp.SHR: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_BITAND == (int64_t)ocpass_ast___M___BinOp___S___BITAND,
               "BinOp.BITAND: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_BITOR == (int64_t)ocpass_ast___M___BinOp___S___BITOR,
               "BinOp.BITOR: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_BITXOR == (int64_t)ocpass_ast___M___BinOp___S___BITXOR,
               "BinOp.BITXOR: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_EQ == (int64_t)ocpass_ast___M___BinOp___S___EQ,
               "BinOp.EQ: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_NE == (int64_t)ocpass_ast___M___BinOp___S___NE,
               "BinOp.NE: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_LT == (int64_t)ocpass_ast___M___BinOp___S___LT,
               "BinOp.LT: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_LE == (int64_t)ocpass_ast___M___BinOp___S___LE,
               "BinOp.LE: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_GT == (int64_t)ocpass_ast___M___BinOp___S___GT,
               "BinOp.GT: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_GE == (int64_t)ocpass_ast___M___BinOp___S___GE,
               "BinOp.GE: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_AND == (int64_t)ocpass_ast___M___BinOp___S___AND,
               "BinOp.AND: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_OR == (int64_t)ocpass_ast___M___BinOp___S___OR,
               "BinOp.OR: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_BinOp_IN == (int64_t)ocpass_ast___M___BinOp___S___IN,
               "BinOp.IN: the C mirror's value drifted from the unit's");

static bool
opaque_census_ast_BinOp___I___enum_ok(int64_t velo__v)
{
    return velo__v == 0 || velo__v == 1 || velo__v == 2 || velo__v == 3 || velo__v == 4 || velo__v == 5 || velo__v == 6 || velo__v == 7 || velo__v == 8 || velo__v == 9 || velo__v == 10 || velo__v == 11 || velo__v == 12 || velo__v == 13 || velo__v == 14 || velo__v == 15 || velo__v == 16 || velo__v == 17 || velo__v == 18 || velo__v == 19 || velo__v == 20;
}

_Static_assert((int64_t)opaque_census_ast_UnOp_NEG == (int64_t)ocpass_ast___M___UnOp___S___NEG,
               "UnOp.NEG: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_UnOp_INVERT == (int64_t)ocpass_ast___M___UnOp___S___INVERT,
               "UnOp.INVERT: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_UnOp_NOT == (int64_t)ocpass_ast___M___UnOp___S___NOT,
               "UnOp.NOT: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_UnOp_POS == (int64_t)ocpass_ast___M___UnOp___S___POS,
               "UnOp.POS: the C mirror's value drifted from the unit's");

static bool
opaque_census_ast_UnOp___I___enum_ok(int64_t velo__v)
{
    return velo__v == 0 || velo__v == 1 || velo__v == 2 || velo__v == 3;
}

_Static_assert((int64_t)opaque_census_ast_AssignOp_SET == (int64_t)ocpass_ast___M___AssignOp___S___SET,
               "AssignOp.SET: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_AssignOp_ADD == (int64_t)ocpass_ast___M___AssignOp___S___ADD,
               "AssignOp.ADD: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_AssignOp_SUB == (int64_t)ocpass_ast___M___AssignOp___S___SUB,
               "AssignOp.SUB: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_AssignOp_MUL == (int64_t)ocpass_ast___M___AssignOp___S___MUL,
               "AssignOp.MUL: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_AssignOp_DIV == (int64_t)ocpass_ast___M___AssignOp___S___DIV,
               "AssignOp.DIV: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_AssignOp_FLOORDIV == (int64_t)ocpass_ast___M___AssignOp___S___FLOORDIV,
               "AssignOp.FLOORDIV: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_AssignOp_MOD == (int64_t)ocpass_ast___M___AssignOp___S___MOD,
               "AssignOp.MOD: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_AssignOp_POW == (int64_t)ocpass_ast___M___AssignOp___S___POW,
               "AssignOp.POW: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_AssignOp_SHL == (int64_t)ocpass_ast___M___AssignOp___S___SHL,
               "AssignOp.SHL: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_AssignOp_SHR == (int64_t)ocpass_ast___M___AssignOp___S___SHR,
               "AssignOp.SHR: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_AssignOp_BITAND == (int64_t)ocpass_ast___M___AssignOp___S___BITAND,
               "AssignOp.BITAND: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_AssignOp_BITOR == (int64_t)ocpass_ast___M___AssignOp___S___BITOR,
               "AssignOp.BITOR: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_AssignOp_BITXOR == (int64_t)ocpass_ast___M___AssignOp___S___BITXOR,
               "AssignOp.BITXOR: the C mirror's value drifted from the unit's");

static bool
opaque_census_ast_AssignOp___I___enum_ok(int64_t velo__v)
{
    return velo__v == 0 || velo__v == 1 || velo__v == 2 || velo__v == 3 || velo__v == 4 || velo__v == 5 || velo__v == 6 || velo__v == 7 || velo__v == 8 || velo__v == 9 || velo__v == 10 || velo__v == 11 || velo__v == 12;
}

_Static_assert((int64_t)opaque_census_ast_PatKind_WILDCARD == (int64_t)ocpass_ast___M___PatKind___S___WILDCARD,
               "PatKind.WILDCARD: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_PatKind_CAPTURE == (int64_t)ocpass_ast___M___PatKind___S___CAPTURE,
               "PatKind.CAPTURE: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_PatKind_LITERAL == (int64_t)ocpass_ast___M___PatKind___S___LITERAL,
               "PatKind.LITERAL: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_PatKind_STRUCT == (int64_t)ocpass_ast___M___PatKind___S___STRUCT,
               "PatKind.STRUCT: the C mirror's value drifted from the unit's");
_Static_assert((int64_t)opaque_census_ast_PatKind_OR == (int64_t)ocpass_ast___M___PatKind___S___OR,
               "PatKind.OR: the C mirror's value drifted from the unit's");

static bool
opaque_census_ast_PatKind___I___enum_ok(int64_t velo__v)
{
    return velo__v == 0 || velo__v == 1 || velo__v == 2 || velo__v == 3 || velo__v == 4;
}

static velo_cgstr *
opaque_census___I___in_str(velo_arena_t *velo__arena, velo_export_str_t velo__s,
           velo_error_code_t *velo__err)
{
    if (velo__s.len < 0 || (velo__s.bytes == NULL && velo__s.len != 0)) {
        *velo__err = VELO_ERROR_INVALID_ARGUMENT;
        return NULL;
    }
    velo_cgstr velo__v = {velo__s.bytes != NULL ? velo__s.bytes : "", velo__s.len};
    return velo_cgstr_dup(velo__arena, &velo__v);
}

static struct ocpass_ast___M___SourcePos *
opaque_census_ast_SourcePos___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_SourcePos *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___SourcePos *)velo__hit;
    }
    struct ocpass_ast___M___SourcePos *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->path = opaque_census___I___in_str(velo__arena, velo__src->path, velo__err);
    velo__o->line = velo__src->line;
    velo__o->col = velo__src->col;
    return velo__o;
}

static struct ocpass_ast___M___Type *
opaque_census_ast_Type___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Type *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Type *)velo__hit;
    }
    struct ocpass_ast___M___Type *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->name = opaque_census___I___in_str(velo__arena, velo__src->name, velo__err);
    velo__o->args = opaque_census_List_ast_Type___I___in(velo__arena, velo__src->args, velo__seen, velo__err);
    velo__o->extents = opaque_census_List_ast_Expr___I___in(velo__arena, velo__src->extents, velo__seen, velo__err);
    velo__o->errors = opaque_census_List_ast_Type___I___in(velo__arena, velo__src->errors, velo__seen, velo__err);
    velo__o->qualifier = opaque_census_List_ast_Type___I___in(velo__arena, velo__src->qualifier, velo__seen, velo__err);
    velo__o->is_func = velo__src->is_func != 0;
    velo__o->func_ret = opaque_census_List_ast_Type___I___in(velo__arena, velo__src->func_ret, velo__seen, velo__err);
    velo__o->is_shared = velo__src->is_shared != 0;
    velo__o->nullable = velo__src->nullable != 0;
    return velo__o;
}

static struct ocpass_ast___M___Ident *
opaque_census_ast_Ident___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Ident *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Ident *)velo__hit;
    }
    struct ocpass_ast___M___Ident *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->name = opaque_census___I___in_str(velo__arena, velo__src->name, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    velo__o->builtin = velo__src->builtin != 0;
    return velo__o;
}

static struct ocpass_ast___M___Int *
opaque_census_ast_Int___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Int *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Int *)velo__hit;
    }
    struct ocpass_ast___M___Int *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->text = opaque_census___I___in_str(velo__arena, velo__src->text, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Float *
opaque_census_ast_Float___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Float *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Float *)velo__hit;
    }
    struct ocpass_ast___M___Float *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->text = opaque_census___I___in_str(velo__arena, velo__src->text, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Str *
opaque_census_ast_Str___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Str *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Str *)velo__hit;
    }
    struct ocpass_ast___M___Str *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->text = opaque_census___I___in_str(velo__arena, velo__src->text, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Bool *
opaque_census_ast_Bool___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Bool *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Bool *)velo__hit;
    }
    struct ocpass_ast___M___Bool *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->value = velo__src->value != 0;
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___NoneLit *
opaque_census_ast_NoneLit___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_NoneLit *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___NoneLit *)velo__hit;
    }
    struct ocpass_ast___M___NoneLit *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Char *
opaque_census_ast_Char___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Char *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Char *)velo__hit;
    }
    struct ocpass_ast___M___Char *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->text = opaque_census___I___in_str(velo__arena, velo__src->text, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Bytes *
opaque_census_ast_Bytes___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Bytes *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Bytes *)velo__hit;
    }
    struct ocpass_ast___M___Bytes *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->text = opaque_census___I___in_str(velo__arena, velo__src->text, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Duration *
opaque_census_ast_Duration___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Duration *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Duration *)velo__hit;
    }
    struct ocpass_ast___M___Duration *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->text = opaque_census___I___in_str(velo__arena, velo__src->text, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Binary *
opaque_census_ast_Binary___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Binary *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Binary *)velo__hit;
    }
    struct ocpass_ast___M___Binary *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    if (!opaque_census_ast_BinOp___I___enum_ok((int64_t)velo__src->op)) {
        *velo__err = VELO_ERROR_INVALID_ARGUMENT;
    }
    velo__o->op = (enum ocpass_ast___M___BinOp)velo__src->op;
    velo__o->lhs = opaque_census_ast_Expr___I___in(velo__arena, velo__src->lhs, velo__seen, velo__err);
    velo__o->rhs = opaque_census_ast_Expr___I___in(velo__arena, velo__src->rhs, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Unary *
opaque_census_ast_Unary___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Unary *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Unary *)velo__hit;
    }
    struct ocpass_ast___M___Unary *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    if (!opaque_census_ast_UnOp___I___enum_ok((int64_t)velo__src->op)) {
        *velo__err = VELO_ERROR_INVALID_ARGUMENT;
    }
    velo__o->op = (enum ocpass_ast___M___UnOp)velo__src->op;
    velo__o->operand = opaque_census_ast_Expr___I___in(velo__arena, velo__src->operand, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___KwArg *
opaque_census_ast_KwArg___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_KwArg *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___KwArg *)velo__hit;
    }
    struct ocpass_ast___M___KwArg *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->name = opaque_census___I___in_str(velo__arena, velo__src->name, velo__err);
    velo__o->value = opaque_census_ast_Expr___I___in(velo__arena, velo__src->value, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Call *
opaque_census_ast_Call___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Call *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Call *)velo__hit;
    }
    struct ocpass_ast___M___Call *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->callee = opaque_census_ast_Expr___I___in(velo__arena, velo__src->callee, velo__seen, velo__err);
    velo__o->args = opaque_census_List_ast_Expr___I___in(velo__arena, velo__src->args, velo__seen, velo__err);
    velo__o->kwargs = opaque_census_List_ast_KwArg___I___in(velo__arena, velo__src->kwargs, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Attr *
opaque_census_ast_Attr___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Attr *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Attr *)velo__hit;
    }
    struct ocpass_ast___M___Attr *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->base = opaque_census_ast_Expr___I___in(velo__arena, velo__src->base, velo__seen, velo__err);
    velo__o->name = opaque_census___I___in_str(velo__arena, velo__src->name, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Index *
opaque_census_ast_Index___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Index *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Index *)velo__hit;
    }
    struct ocpass_ast___M___Index *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->base = opaque_census_ast_Expr___I___in(velo__arena, velo__src->base, velo__seen, velo__err);
    velo__o->index = opaque_census_ast_Expr___I___in(velo__arena, velo__src->index, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___MultiIndex *
opaque_census_ast_MultiIndex___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_MultiIndex *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___MultiIndex *)velo__hit;
    }
    struct ocpass_ast___M___MultiIndex *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->base = opaque_census_ast_Expr___I___in(velo__arena, velo__src->base, velo__seen, velo__err);
    velo__o->indices = opaque_census_List_ast_Expr___I___in(velo__arena, velo__src->indices, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Propagate *
opaque_census_ast_Propagate___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Propagate *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Propagate *)velo__hit;
    }
    struct ocpass_ast___M___Propagate *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->value = opaque_census_ast_Expr___I___in(velo__arena, velo__src->value, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___ListLit *
opaque_census_ast_ListLit___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_ListLit *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___ListLit *)velo__hit;
    }
    struct ocpass_ast___M___ListLit *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->elements = opaque_census_List_ast_Expr___I___in(velo__arena, velo__src->elements, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___TupleLit *
opaque_census_ast_TupleLit___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_TupleLit *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___TupleLit *)velo__hit;
    }
    struct ocpass_ast___M___TupleLit *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->elements = opaque_census_List_ast_Expr___I___in(velo__arena, velo__src->elements, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___SetLit *
opaque_census_ast_SetLit___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_SetLit *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___SetLit *)velo__hit;
    }
    struct ocpass_ast___M___SetLit *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->elements = opaque_census_List_ast_Expr___I___in(velo__arena, velo__src->elements, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___DictLit *
opaque_census_ast_DictLit___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_DictLit *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___DictLit *)velo__hit;
    }
    struct ocpass_ast___M___DictLit *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->keys = opaque_census_List_ast_Expr___I___in(velo__arena, velo__src->keys, velo__seen, velo__err);
    velo__o->values = opaque_census_List_ast_Expr___I___in(velo__arena, velo__src->values, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Cond *
opaque_census_ast_Cond___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Cond *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Cond *)velo__hit;
    }
    struct ocpass_ast___M___Cond *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->cond = opaque_census_ast_Expr___I___in(velo__arena, velo__src->cond, velo__seen, velo__err);
    velo__o->then_expr = opaque_census_ast_Expr___I___in(velo__arena, velo__src->then_expr, velo__seen, velo__err);
    velo__o->else_expr = opaque_census_ast_Expr___I___in(velo__arena, velo__src->else_expr, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Slice *
opaque_census_ast_Slice___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Slice *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Slice *)velo__hit;
    }
    struct ocpass_ast___M___Slice *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->base = opaque_census_ast_Expr___I___in(velo__arena, velo__src->base, velo__seen, velo__err);
    velo__o->has_start = velo__src->has_start != 0;
    velo__o->start = opaque_census_ast_Expr___I___in(velo__arena, velo__src->start, velo__seen, velo__err);
    velo__o->has_stop = velo__src->has_stop != 0;
    velo__o->stop = opaque_census_ast_Expr___I___in(velo__arena, velo__src->stop, velo__seen, velo__err);
    velo__o->has_step = velo__src->has_step != 0;
    velo__o->step = opaque_census_ast_Expr___I___in(velo__arena, velo__src->step, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Opaque *
opaque_census_ast_Opaque___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Opaque *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Opaque *)velo__hit;
    }
    struct ocpass_ast___M___Opaque *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->handle = velo__src->handle;
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Let *
opaque_census_ast_Let___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Let *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Let *)velo__hit;
    }
    struct ocpass_ast___M___Let *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->name = opaque_census___I___in_str(velo__arena, velo__src->name, velo__err);
    velo__o->mutable = velo__src->mutable != 0;
    velo__o->has_type = velo__src->has_type != 0;
    velo__o->type_ann = opaque_census_ast_Type___I___in(velo__arena, velo__src->type_ann, velo__seen, velo__err);
    velo__o->has_init = velo__src->has_init != 0;
    velo__o->init = opaque_census_ast_Expr___I___in(velo__arena, velo__src->init, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Assign *
opaque_census_ast_Assign___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Assign *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Assign *)velo__hit;
    }
    struct ocpass_ast___M___Assign *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->target = opaque_census_ast_Expr___I___in(velo__arena, velo__src->target, velo__seen, velo__err);
    if (!opaque_census_ast_AssignOp___I___enum_ok((int64_t)velo__src->op)) {
        *velo__err = VELO_ERROR_INVALID_ARGUMENT;
    }
    velo__o->op = (enum ocpass_ast___M___AssignOp)velo__src->op;
    velo__o->value = opaque_census_ast_Expr___I___in(velo__arena, velo__src->value, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___ExprStmt *
opaque_census_ast_ExprStmt___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_ExprStmt *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___ExprStmt *)velo__hit;
    }
    struct ocpass_ast___M___ExprStmt *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->value = opaque_census_ast_Expr___I___in(velo__arena, velo__src->value, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Return *
opaque_census_ast_Return___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Return *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Return *)velo__hit;
    }
    struct ocpass_ast___M___Return *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->has_value = velo__src->has_value != 0;
    velo__o->value = opaque_census_ast_Expr___I___in(velo__arena, velo__src->value, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Fail *
opaque_census_ast_Fail___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Fail *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Fail *)velo__hit;
    }
    struct ocpass_ast___M___Fail *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->value = opaque_census_ast_Expr___I___in(velo__arena, velo__src->value, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___If *
opaque_census_ast_If___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_If *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___If *)velo__hit;
    }
    struct ocpass_ast___M___If *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->cond = opaque_census_ast_Expr___I___in(velo__arena, velo__src->cond, velo__seen, velo__err);
    velo__o->then_body = opaque_census_List_ast_Stmt___I___in(velo__arena, velo__src->then_body, velo__seen, velo__err);
    velo__o->else_body = opaque_census_List_ast_Stmt___I___in(velo__arena, velo__src->else_body, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___While *
opaque_census_ast_While___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_While *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___While *)velo__hit;
    }
    struct ocpass_ast___M___While *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->cond = opaque_census_ast_Expr___I___in(velo__arena, velo__src->cond, velo__seen, velo__err);
    velo__o->body = opaque_census_List_ast_Stmt___I___in(velo__arena, velo__src->body, velo__seen, velo__err);
    velo__o->has_label = velo__src->has_label != 0;
    velo__o->label = opaque_census___I___in_str(velo__arena, velo__src->label, velo__err);
    velo__o->is_coop = velo__src->is_coop != 0;
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___For *
opaque_census_ast_For___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_For *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___For *)velo__hit;
    }
    struct ocpass_ast___M___For *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->var_name = opaque_census___I___in_str(velo__arena, velo__src->var_name, velo__err);
    velo__o->has_type = velo__src->has_type != 0;
    velo__o->var_type = opaque_census_ast_Type___I___in(velo__arena, velo__src->var_type, velo__seen, velo__err);
    velo__o->iterable = opaque_census_ast_Expr___I___in(velo__arena, velo__src->iterable, velo__seen, velo__err);
    velo__o->body = opaque_census_List_ast_Stmt___I___in(velo__arena, velo__src->body, velo__seen, velo__err);
    velo__o->has_label = velo__src->has_label != 0;
    velo__o->label = opaque_census___I___in_str(velo__arena, velo__src->label, velo__err);
    velo__o->is_coop = velo__src->is_coop != 0;
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Block *
opaque_census_ast_Block___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Block *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Block *)velo__hit;
    }
    struct ocpass_ast___M___Block *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->body = opaque_census_List_ast_Stmt___I___in(velo__arena, velo__src->body, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Pass *
opaque_census_ast_Pass___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Pass *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Pass *)velo__hit;
    }
    struct ocpass_ast___M___Pass *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Break *
opaque_census_ast_Break___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Break *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Break *)velo__hit;
    }
    struct ocpass_ast___M___Break *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->has_label = velo__src->has_label != 0;
    velo__o->label = opaque_census___I___in_str(velo__arena, velo__src->label, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Continue *
opaque_census_ast_Continue___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Continue *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Continue *)velo__hit;
    }
    struct ocpass_ast___M___Continue *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->has_label = velo__src->has_label != 0;
    velo__o->label = opaque_census___I___in_str(velo__arena, velo__src->label, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Sleep *
opaque_census_ast_Sleep___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Sleep *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Sleep *)velo__hit;
    }
    struct ocpass_ast___M___Sleep *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->duration = opaque_census_ast_Expr___I___in(velo__arena, velo__src->duration, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Defer *
opaque_census_ast_Defer___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Defer *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Defer *)velo__hit;
    }
    struct ocpass_ast___M___Defer *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->body = opaque_census_List_ast_Stmt___I___in(velo__arena, velo__src->body, velo__seen, velo__err);
    velo__o->on_error_only = velo__src->on_error_only != 0;
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___With *
opaque_census_ast_With___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_With *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___With *)velo__hit;
    }
    struct ocpass_ast___M___With *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->name = opaque_census___I___in_str(velo__arena, velo__src->name, velo__err);
    velo__o->has_deadline = velo__src->has_deadline != 0;
    velo__o->deadline = opaque_census_ast_Expr___I___in(velo__arena, velo__src->deadline, velo__seen, velo__err);
    velo__o->has_isolate = velo__src->has_isolate != 0;
    velo__o->isolate = opaque_census_ast_Expr___I___in(velo__arena, velo__src->isolate, velo__seen, velo__err);
    velo__o->body = opaque_census_List_ast_Stmt___I___in(velo__arena, velo__src->body, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Pattern *
opaque_census_ast_Pattern___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Pattern *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Pattern *)velo__hit;
    }
    struct ocpass_ast___M___Pattern *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    if (!opaque_census_ast_PatKind___I___enum_ok((int64_t)velo__src->kind)) {
        *velo__err = VELO_ERROR_INVALID_ARGUMENT;
    }
    velo__o->kind = (enum ocpass_ast___M___PatKind)velo__src->kind;
    velo__o->name = opaque_census___I___in_str(velo__arena, velo__src->name, velo__err);
    velo__o->literal = opaque_census_List_ast_Expr___I___in(velo__arena, velo__src->literal, velo__seen, velo__err);
    velo__o->subpatterns = opaque_census_List_ast_Pattern___I___in(velo__arena, velo__src->subpatterns, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___MatchArm *
opaque_census_ast_MatchArm___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_MatchArm *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___MatchArm *)velo__hit;
    }
    struct ocpass_ast___M___MatchArm *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->pattern = opaque_census_ast_Pattern___I___in(velo__arena, velo__src->pattern, velo__seen, velo__err);
    velo__o->has_guard = velo__src->has_guard != 0;
    velo__o->guard = opaque_census_ast_Expr___I___in(velo__arena, velo__src->guard, velo__seen, velo__err);
    velo__o->body = opaque_census_List_ast_Stmt___I___in(velo__arena, velo__src->body, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Match *
opaque_census_ast_Match___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Match *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Match *)velo__hit;
    }
    struct ocpass_ast___M___Match *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->subject = opaque_census_ast_Expr___I___in(velo__arena, velo__src->subject, velo__seen, velo__err);
    velo__o->arms = opaque_census_List_ast_MatchArm___I___in(velo__arena, velo__src->arms, velo__seen, velo__err);
    velo__o->pos = opaque_census_List_ast_SourcePos___I___in(velo__arena, velo__src->pos, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___Param *
opaque_census_ast_Param___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Param *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Param *)velo__hit;
    }
    struct ocpass_ast___M___Param *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->name = opaque_census___I___in_str(velo__arena, velo__src->name, velo__err);
    velo__o->type_ann = opaque_census_ast_Type___I___in(velo__arena, velo__src->type_ann, velo__seen, velo__err);
    velo__o->mutable = velo__src->mutable != 0;
    velo__o->keyword_only = velo__src->keyword_only != 0;
    velo__o->has_default = velo__src->has_default != 0;
    velo__o->is_vararg = velo__src->is_vararg != 0;
    velo__o->has_type = velo__src->has_type != 0;
    velo__o->positional_only = velo__src->positional_only != 0;
    return velo__o;
}

static struct ocpass_ast___M___Meta *
opaque_census_ast_Meta___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_Meta *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___Meta *)velo__hit;
    }
    struct ocpass_ast___M___Meta *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->name = opaque_census___I___in_str(velo__arena, velo__src->name, velo__err);
    velo__o->args = opaque_census_List_ast_Expr___I___in(velo__arena, velo__src->args, velo__seen, velo__err);
    velo__o->kwargs = opaque_census_List_ast_KwArg___I___in(velo__arena, velo__src->kwargs, velo__seen, velo__err);
    return velo__o;
}

static struct ocpass_ast___M___TaskDecl *
opaque_census_ast_TaskDecl___I___in(velo_arena_t *velo__arena, const struct opaque_census_ast_TaskDecl *velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (velo__src == NULL || *velo__err != VELO_SUCCESS) {
        return NULL;
    }
    void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src);
    if (velo__hit != NULL) {
        return (struct ocpass_ast___M___TaskDecl *)velo__hit;
    }
    struct ocpass_ast___M___TaskDecl *velo__o = velo_cgalloc(velo__arena, sizeof *velo__o);
    if (velo__o == NULL) {
        return NULL;
    }
    velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o);
    velo__o->name = opaque_census___I___in_str(velo__arena, velo__src->name, velo__err);
    velo__o->params = opaque_census_List_ast_Param___I___in(velo__arena, velo__src->params, velo__seen, velo__err);
    velo__o->has_ret = velo__src->has_ret != 0;
    velo__o->ret_type = opaque_census_ast_Type___I___in(velo__arena, velo__src->ret_type, velo__seen, velo__err);
    velo__o->body = opaque_census_List_ast_Stmt___I___in(velo__arena, velo__src->body, velo__seen, velo__err);
    velo__o->doc = opaque_census___I___in_str(velo__arena, velo__src->doc, velo__err);
    velo__o->is_async = velo__src->is_async != 0;
    velo__o->has_body = velo__src->has_body != 0;
    velo__o->is_generator = velo__src->is_generator != 0;
    velo__o->metas = opaque_census_List_ast_Meta___I___in(velo__arena, velo__src->metas, velo__seen, velo__err);
    velo__o->type_params = opaque_census_List_str___I___in(velo__arena, velo__src->type_params, velo__err);
    return velo__o;
}

static velo_cgproto
opaque_census_ast_Expr___I___in(velo_arena_t *velo__arena, struct opaque_census_ast_Expr velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    velo_cgproto velo__o = {VELO_CGPROTO_NONE_TAG, NULL};
    if (*velo__err != VELO_SUCCESS) {
        return velo__o;
    }
    switch (velo__src.tag) {
    case opaque_census_ast_Expr_NONE:
        return velo__o;
    case opaque_census_ast_Expr_Ident:
        velo__o.velo__obj = opaque_census_ast_Ident___I___in(velo__arena, velo__src.as.Ident,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 2 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_Int:
        velo__o.velo__obj = opaque_census_ast_Int___I___in(velo__arena, velo__src.as.Int,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 3 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_Float:
        velo__o.velo__obj = opaque_census_ast_Float___I___in(velo__arena, velo__src.as.Float,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 4 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_Str:
        velo__o.velo__obj = opaque_census_ast_Str___I___in(velo__arena, velo__src.as.Str,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 5 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_Bool:
        velo__o.velo__obj = opaque_census_ast_Bool___I___in(velo__arena, velo__src.as.Bool,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 6 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_NoneLit:
        velo__o.velo__obj = opaque_census_ast_NoneLit___I___in(velo__arena, velo__src.as.NoneLit,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 7 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_Char:
        velo__o.velo__obj = opaque_census_ast_Char___I___in(velo__arena, velo__src.as.Char,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 8 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_Bytes:
        velo__o.velo__obj = opaque_census_ast_Bytes___I___in(velo__arena, velo__src.as.Bytes,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 9 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_Duration:
        velo__o.velo__obj = opaque_census_ast_Duration___I___in(velo__arena, velo__src.as.Duration,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 10 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_Binary:
        velo__o.velo__obj = opaque_census_ast_Binary___I___in(velo__arena, velo__src.as.Binary,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 11 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_Unary:
        velo__o.velo__obj = opaque_census_ast_Unary___I___in(velo__arena, velo__src.as.Unary,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 12 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_Call:
        velo__o.velo__obj = opaque_census_ast_Call___I___in(velo__arena, velo__src.as.Call,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 14 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_Attr:
        velo__o.velo__obj = opaque_census_ast_Attr___I___in(velo__arena, velo__src.as.Attr,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 15 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_Index:
        velo__o.velo__obj = opaque_census_ast_Index___I___in(velo__arena, velo__src.as.Index,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 16 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_MultiIndex:
        velo__o.velo__obj = opaque_census_ast_MultiIndex___I___in(velo__arena, velo__src.as.MultiIndex,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 17 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_Propagate:
        velo__o.velo__obj = opaque_census_ast_Propagate___I___in(velo__arena, velo__src.as.Propagate,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 18 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_ListLit:
        velo__o.velo__obj = opaque_census_ast_ListLit___I___in(velo__arena, velo__src.as.ListLit,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 19 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_TupleLit:
        velo__o.velo__obj = opaque_census_ast_TupleLit___I___in(velo__arena, velo__src.as.TupleLit,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 20 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_SetLit:
        velo__o.velo__obj = opaque_census_ast_SetLit___I___in(velo__arena, velo__src.as.SetLit,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 21 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_DictLit:
        velo__o.velo__obj = opaque_census_ast_DictLit___I___in(velo__arena, velo__src.as.DictLit,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 22 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_Cond:
        velo__o.velo__obj = opaque_census_ast_Cond___I___in(velo__arena, velo__src.as.Cond,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 23 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_Slice:
        velo__o.velo__obj = opaque_census_ast_Slice___I___in(velo__arena, velo__src.as.Slice,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 24 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Expr_Opaque:
        velo__o.velo__obj = opaque_census_ast_Opaque___I___in(velo__arena, velo__src.as.Opaque,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 25 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    default:
        *velo__err = VELO_ERROR_INVALID_ARGUMENT;
        return velo__o;
    }
}

static velo_cgproto
opaque_census_ast_Stmt___I___in(velo_arena_t *velo__arena, struct opaque_census_ast_Stmt velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    velo_cgproto velo__o = {VELO_CGPROTO_NONE_TAG, NULL};
    if (*velo__err != VELO_SUCCESS) {
        return velo__o;
    }
    switch (velo__src.tag) {
    case opaque_census_ast_Stmt_NONE:
        return velo__o;
    case opaque_census_ast_Stmt_Let:
        velo__o.velo__obj = opaque_census_ast_Let___I___in(velo__arena, velo__src.as.Let,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 26 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Stmt_Assign:
        velo__o.velo__obj = opaque_census_ast_Assign___I___in(velo__arena, velo__src.as.Assign,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 27 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Stmt_ExprStmt:
        velo__o.velo__obj = opaque_census_ast_ExprStmt___I___in(velo__arena, velo__src.as.ExprStmt,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 28 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Stmt_Return:
        velo__o.velo__obj = opaque_census_ast_Return___I___in(velo__arena, velo__src.as.Return,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 29 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Stmt_Fail:
        velo__o.velo__obj = opaque_census_ast_Fail___I___in(velo__arena, velo__src.as.Fail,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 30 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Stmt_If:
        velo__o.velo__obj = opaque_census_ast_If___I___in(velo__arena, velo__src.as.If,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 31 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Stmt_While:
        velo__o.velo__obj = opaque_census_ast_While___I___in(velo__arena, velo__src.as.While,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 32 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Stmt_For:
        velo__o.velo__obj = opaque_census_ast_For___I___in(velo__arena, velo__src.as.For,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 33 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Stmt_Block:
        velo__o.velo__obj = opaque_census_ast_Block___I___in(velo__arena, velo__src.as.Block,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 34 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Stmt_Pass:
        velo__o.velo__obj = opaque_census_ast_Pass___I___in(velo__arena, velo__src.as.Pass,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 35 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Stmt_Break:
        velo__o.velo__obj = opaque_census_ast_Break___I___in(velo__arena, velo__src.as.Break,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 36 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Stmt_Continue:
        velo__o.velo__obj = opaque_census_ast_Continue___I___in(velo__arena, velo__src.as.Continue,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 37 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Stmt_Sleep:
        velo__o.velo__obj = opaque_census_ast_Sleep___I___in(velo__arena, velo__src.as.Sleep,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 38 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Stmt_Defer:
        velo__o.velo__obj = opaque_census_ast_Defer___I___in(velo__arena, velo__src.as.Defer,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 39 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Stmt_With:
        velo__o.velo__obj = opaque_census_ast_With___I___in(velo__arena, velo__src.as.With,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 40 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Stmt_Match:
        velo__o.velo__obj = opaque_census_ast_Match___I___in(velo__arena, velo__src.as.Match,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 43 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    case opaque_census_ast_Stmt_Opaque:
        velo__o.velo__obj = opaque_census_ast_Opaque___I___in(velo__arena, velo__src.as.Opaque,
                                     velo__seen, velo__err);
        velo__o.velo__tag = velo__o.velo__obj != NULL ? 25 : VELO_CGPROTO_NONE_TAG;
        return velo__o;
    default:
        *velo__err = VELO_ERROR_INVALID_ARGUMENT;
        return velo__o;
    }
}

static velo_list_i64 *
opaque_census_List_ast_Param___I___in(velo_arena_t *velo__arena, struct opaque_census_List_ast_Param velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    if (velo__src.len < 0 || (velo__src.items == NULL && velo__src.len != 0)) {
        *velo__err = VELO_ERROR_INVALID_ARGUMENT;
        return NULL;
    }
    velo_list_i64 *velo__o = velo_cglist_i64_blank(velo__arena, velo__src.len);
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    for (int64_t velo__k = 0; velo__k < velo__src.len && *velo__err == VELO_SUCCESS;
         velo__k++) {
        velo__o->velo__items[velo__k] = (int64_t)(uintptr_t)opaque_census_ast_Param___I___in(
            velo__arena, velo__src.items[velo__k], velo__seen, velo__err);
    }
    return velo__o;
}

static velo_list_i64 *
opaque_census_List_ast_Type___I___in(velo_arena_t *velo__arena, struct opaque_census_List_ast_Type velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    if (velo__src.len < 0 || (velo__src.items == NULL && velo__src.len != 0)) {
        *velo__err = VELO_ERROR_INVALID_ARGUMENT;
        return NULL;
    }
    velo_list_i64 *velo__o = velo_cglist_i64_blank(velo__arena, velo__src.len);
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    for (int64_t velo__k = 0; velo__k < velo__src.len && *velo__err == VELO_SUCCESS;
         velo__k++) {
        velo__o->velo__items[velo__k] = (int64_t)(uintptr_t)opaque_census_ast_Type___I___in(
            velo__arena, velo__src.items[velo__k], velo__seen, velo__err);
    }
    return velo__o;
}

static velo_list_i64 *
opaque_census_List_ast_Expr___I___in(velo_arena_t *velo__arena, struct opaque_census_List_ast_Expr velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    if (velo__src.len < 0 || (velo__src.items == NULL && velo__src.len != 0)) {
        *velo__err = VELO_ERROR_INVALID_ARGUMENT;
        return NULL;
    }
    velo_list_i64 *velo__o = velo_cglist_i64_blank(velo__arena, velo__src.len);
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    for (int64_t velo__k = 0; velo__k < velo__src.len && *velo__err == VELO_SUCCESS;
         velo__k++) {
        velo__o->velo__items[velo__k] = (int64_t)(uintptr_t)velo_cgproto_cell(
            velo__arena, opaque_census_ast_Expr___I___in(velo__arena, velo__src.items[velo__k],
                                    velo__seen, velo__err));
    }
    return velo__o;
}

static velo_list_i64 *
opaque_census_List_ast_SourcePos___I___in(velo_arena_t *velo__arena, struct opaque_census_List_ast_SourcePos velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    if (velo__src.len < 0 || (velo__src.items == NULL && velo__src.len != 0)) {
        *velo__err = VELO_ERROR_INVALID_ARGUMENT;
        return NULL;
    }
    velo_list_i64 *velo__o = velo_cglist_i64_blank(velo__arena, velo__src.len);
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    for (int64_t velo__k = 0; velo__k < velo__src.len && *velo__err == VELO_SUCCESS;
         velo__k++) {
        velo__o->velo__items[velo__k] = (int64_t)(uintptr_t)opaque_census_ast_SourcePos___I___in(
            velo__arena, velo__src.items[velo__k], velo__seen, velo__err);
    }
    return velo__o;
}

static velo_list_i64 *
opaque_census_List_ast_KwArg___I___in(velo_arena_t *velo__arena, struct opaque_census_List_ast_KwArg velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    if (velo__src.len < 0 || (velo__src.items == NULL && velo__src.len != 0)) {
        *velo__err = VELO_ERROR_INVALID_ARGUMENT;
        return NULL;
    }
    velo_list_i64 *velo__o = velo_cglist_i64_blank(velo__arena, velo__src.len);
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    for (int64_t velo__k = 0; velo__k < velo__src.len && *velo__err == VELO_SUCCESS;
         velo__k++) {
        velo__o->velo__items[velo__k] = (int64_t)(uintptr_t)opaque_census_ast_KwArg___I___in(
            velo__arena, velo__src.items[velo__k], velo__seen, velo__err);
    }
    return velo__o;
}

static velo_list_i64 *
opaque_census_List_ast_Stmt___I___in(velo_arena_t *velo__arena, struct opaque_census_List_ast_Stmt velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    if (velo__src.len < 0 || (velo__src.items == NULL && velo__src.len != 0)) {
        *velo__err = VELO_ERROR_INVALID_ARGUMENT;
        return NULL;
    }
    velo_list_i64 *velo__o = velo_cglist_i64_blank(velo__arena, velo__src.len);
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    for (int64_t velo__k = 0; velo__k < velo__src.len && *velo__err == VELO_SUCCESS;
         velo__k++) {
        velo__o->velo__items[velo__k] = (int64_t)(uintptr_t)velo_cgproto_cell(
            velo__arena, opaque_census_ast_Stmt___I___in(velo__arena, velo__src.items[velo__k],
                                    velo__seen, velo__err));
    }
    return velo__o;
}

static velo_list_i64 *
opaque_census_List_ast_MatchArm___I___in(velo_arena_t *velo__arena, struct opaque_census_List_ast_MatchArm velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    if (velo__src.len < 0 || (velo__src.items == NULL && velo__src.len != 0)) {
        *velo__err = VELO_ERROR_INVALID_ARGUMENT;
        return NULL;
    }
    velo_list_i64 *velo__o = velo_cglist_i64_blank(velo__arena, velo__src.len);
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    for (int64_t velo__k = 0; velo__k < velo__src.len && *velo__err == VELO_SUCCESS;
         velo__k++) {
        velo__o->velo__items[velo__k] = (int64_t)(uintptr_t)opaque_census_ast_MatchArm___I___in(
            velo__arena, velo__src.items[velo__k], velo__seen, velo__err);
    }
    return velo__o;
}

static velo_list_i64 *
opaque_census_List_ast_Pattern___I___in(velo_arena_t *velo__arena, struct opaque_census_List_ast_Pattern velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    if (velo__src.len < 0 || (velo__src.items == NULL && velo__src.len != 0)) {
        *velo__err = VELO_ERROR_INVALID_ARGUMENT;
        return NULL;
    }
    velo_list_i64 *velo__o = velo_cglist_i64_blank(velo__arena, velo__src.len);
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    for (int64_t velo__k = 0; velo__k < velo__src.len && *velo__err == VELO_SUCCESS;
         velo__k++) {
        velo__o->velo__items[velo__k] = (int64_t)(uintptr_t)opaque_census_ast_Pattern___I___in(
            velo__arena, velo__src.items[velo__k], velo__seen, velo__err);
    }
    return velo__o;
}

static velo_list_i64 *
opaque_census_List_ast_Meta___I___in(velo_arena_t *velo__arena, struct opaque_census_List_ast_Meta velo__src,
    velo_cgptrmap *velo__seen, velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    if (velo__src.len < 0 || (velo__src.items == NULL && velo__src.len != 0)) {
        *velo__err = VELO_ERROR_INVALID_ARGUMENT;
        return NULL;
    }
    velo_list_i64 *velo__o = velo_cglist_i64_blank(velo__arena, velo__src.len);
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    for (int64_t velo__k = 0; velo__k < velo__src.len && *velo__err == VELO_SUCCESS;
         velo__k++) {
        velo__o->velo__items[velo__k] = (int64_t)(uintptr_t)opaque_census_ast_Meta___I___in(
            velo__arena, velo__src.items[velo__k], velo__seen, velo__err);
    }
    return velo__o;
}

static velo_list_i64 *
opaque_census_List_str___I___in(velo_arena_t *velo__arena, struct opaque_census_List_str velo__src,
    velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    if (velo__src.len < 0 || (velo__src.items == NULL && velo__src.len != 0)) {
        *velo__err = VELO_ERROR_INVALID_ARGUMENT;
        return NULL;
    }
    velo_list_i64 *velo__o = velo_cglist_i64_blank(velo__arena, velo__src.len);
    if (*velo__err != VELO_SUCCESS) {
        return NULL;
    }
    for (int64_t velo__k = 0; velo__k < velo__src.len && *velo__err == VELO_SUCCESS;
         velo__k++) {
        velo__o->velo__items[velo__k] = (int64_t)(uintptr_t)opaque_census___I___in_str(
            velo__arena, velo__src.items[velo__k], velo__err);
    }
    return velo__o;
}

static struct opaque_census_List_int
opaque_census_List_int___I___out(velo_export_arena_t *velo__out, const velo_list_i64 *velo__src,
    velo_error_code_t *velo__err)
{
    struct opaque_census_List_int velo__o = {(int64_t *)0, 0};
    if (velo__src == NULL || velo__src->velo__len <= 0 || *velo__err != VELO_SUCCESS) {
        return velo__o;
    }
    if ((uint64_t)velo__src->velo__len > SIZE_MAX / sizeof *velo__o.items) {
        *velo__err = VELO_ERROR_OUT_OF_MEMORY;
        return velo__o;
    }
    velo__o.items = velo_cgalloc(&velo__out->velo__arena,
                                 (size_t)velo__src->velo__len * sizeof *velo__o.items);
    if (velo__o.items == NULL) {
        return velo__o;
    }
    velo__o.len = velo__src->velo__len;
    for (int64_t velo__k = 0; velo__k < velo__o.len && *velo__err == VELO_SUCCESS;
         velo__k++) {
        velo__o.items[velo__k] = velo__src->velo__items[velo__k];
    }
    return velo__o;
}

/* The `@export` shape tables: the mirrors' layouts as field kinds
 * and offsets, for velo/lang/exportvalue.c's generic VM-value <-> mirror converter.
 * Every number is offsetof/sizeof on the mirror itself. */
_Static_assert(offsetof(struct opaque_census_List_ast_Param, items) == offsetof(velo_export_list_view_t, items) &&
               offsetof(struct opaque_census_List_ast_Param, len) == offsetof(velo_export_list_view_t, len) &&
               sizeof(struct opaque_census_List_ast_Param) == sizeof(velo_export_list_view_t),
               "List[ast_Param]: the list mirror's layout drifted from velo_export_list_view_t");
_Static_assert(offsetof(struct opaque_census_List_ast_Type, items) == offsetof(velo_export_list_view_t, items) &&
               offsetof(struct opaque_census_List_ast_Type, len) == offsetof(velo_export_list_view_t, len) &&
               sizeof(struct opaque_census_List_ast_Type) == sizeof(velo_export_list_view_t),
               "List[ast_Type]: the list mirror's layout drifted from velo_export_list_view_t");
_Static_assert(offsetof(struct opaque_census_List_ast_Expr, items) == offsetof(velo_export_list_view_t, items) &&
               offsetof(struct opaque_census_List_ast_Expr, len) == offsetof(velo_export_list_view_t, len) &&
               sizeof(struct opaque_census_List_ast_Expr) == sizeof(velo_export_list_view_t),
               "List[ast_Expr]: the list mirror's layout drifted from velo_export_list_view_t");
_Static_assert(offsetof(struct opaque_census_List_ast_SourcePos, items) == offsetof(velo_export_list_view_t, items) &&
               offsetof(struct opaque_census_List_ast_SourcePos, len) == offsetof(velo_export_list_view_t, len) &&
               sizeof(struct opaque_census_List_ast_SourcePos) == sizeof(velo_export_list_view_t),
               "List[ast_SourcePos]: the list mirror's layout drifted from velo_export_list_view_t");
_Static_assert(offsetof(struct opaque_census_List_ast_KwArg, items) == offsetof(velo_export_list_view_t, items) &&
               offsetof(struct opaque_census_List_ast_KwArg, len) == offsetof(velo_export_list_view_t, len) &&
               sizeof(struct opaque_census_List_ast_KwArg) == sizeof(velo_export_list_view_t),
               "List[ast_KwArg]: the list mirror's layout drifted from velo_export_list_view_t");
_Static_assert(offsetof(struct opaque_census_List_ast_Stmt, items) == offsetof(velo_export_list_view_t, items) &&
               offsetof(struct opaque_census_List_ast_Stmt, len) == offsetof(velo_export_list_view_t, len) &&
               sizeof(struct opaque_census_List_ast_Stmt) == sizeof(velo_export_list_view_t),
               "List[ast_Stmt]: the list mirror's layout drifted from velo_export_list_view_t");
_Static_assert(offsetof(struct opaque_census_List_ast_MatchArm, items) == offsetof(velo_export_list_view_t, items) &&
               offsetof(struct opaque_census_List_ast_MatchArm, len) == offsetof(velo_export_list_view_t, len) &&
               sizeof(struct opaque_census_List_ast_MatchArm) == sizeof(velo_export_list_view_t),
               "List[ast_MatchArm]: the list mirror's layout drifted from velo_export_list_view_t");
_Static_assert(offsetof(struct opaque_census_List_ast_Pattern, items) == offsetof(velo_export_list_view_t, items) &&
               offsetof(struct opaque_census_List_ast_Pattern, len) == offsetof(velo_export_list_view_t, len) &&
               sizeof(struct opaque_census_List_ast_Pattern) == sizeof(velo_export_list_view_t),
               "List[ast_Pattern]: the list mirror's layout drifted from velo_export_list_view_t");
_Static_assert(offsetof(struct opaque_census_List_ast_Meta, items) == offsetof(velo_export_list_view_t, items) &&
               offsetof(struct opaque_census_List_ast_Meta, len) == offsetof(velo_export_list_view_t, len) &&
               sizeof(struct opaque_census_List_ast_Meta) == sizeof(velo_export_list_view_t),
               "List[ast_Meta]: the list mirror's layout drifted from velo_export_list_view_t");
_Static_assert(offsetof(struct opaque_census_List_str, items) == offsetof(velo_export_list_view_t, items) &&
               offsetof(struct opaque_census_List_str, len) == offsetof(velo_export_list_view_t, len) &&
               sizeof(struct opaque_census_List_str) == sizeof(velo_export_list_view_t),
               "List[str]: the list mirror's layout drifted from velo_export_list_view_t");
_Static_assert(offsetof(struct opaque_census_List_int, items) == offsetof(velo_export_list_view_t, items) &&
               offsetof(struct opaque_census_List_int, len) == offsetof(velo_export_list_view_t, len) &&
               sizeof(struct opaque_census_List_int) == sizeof(velo_export_list_view_t),
               "List[int]: the list mirror's layout drifted from velo_export_list_view_t");

static const int64_t opaque_census_ast_BinOp___I___enumvals[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20};
static const velo_export_enum_t opaque_census_ast_BinOp___I___enum = {"ast.BinOp", 21, opaque_census_ast_BinOp___I___enumvals, false};

static const int64_t opaque_census_ast_UnOp___I___enumvals[] = {0, 1, 2, 3};
static const velo_export_enum_t opaque_census_ast_UnOp___I___enum = {"ast.UnOp", 4, opaque_census_ast_UnOp___I___enumvals, false};

static const int64_t opaque_census_ast_AssignOp___I___enumvals[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
static const velo_export_enum_t opaque_census_ast_AssignOp___I___enum = {"ast.AssignOp", 13, opaque_census_ast_AssignOp___I___enumvals, false};

static const int64_t opaque_census_ast_PatKind___I___enumvals[] = {0, 1, 2, 3, 4};
static const velo_export_enum_t opaque_census_ast_PatKind___I___enum = {"ast.PatKind", 5, opaque_census_ast_PatKind___I___enumvals, false};

static const velo_export_field_t opaque_census_ast_SourcePos___I___fields[] = {
    {"path", (uint32_t)offsetof(struct opaque_census_ast_SourcePos, path), (uint32_t)sizeof(((struct opaque_census_ast_SourcePos *)0)->path),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"line", (uint32_t)offsetof(struct opaque_census_ast_SourcePos, line), (uint32_t)sizeof(((struct opaque_census_ast_SourcePos *)0)->line),
     VELO_EXPORT_KIND_INT, 0, 0, NULL, NULL, NULL},
    {"col", (uint32_t)offsetof(struct opaque_census_ast_SourcePos, col), (uint32_t)sizeof(((struct opaque_census_ast_SourcePos *)0)->col),
     VELO_EXPORT_KIND_INT, 0, 0, NULL, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_SourcePos = {"ast.SourcePos", (uint32_t)sizeof(struct opaque_census_ast_SourcePos), (uint32_t)_Alignof(struct opaque_census_ast_SourcePos), 3, opaque_census_ast_SourcePos___I___fields};

static const velo_export_field_t opaque_census_ast_Type___I___fields[] = {
    {"name", (uint32_t)offsetof(struct opaque_census_ast_Type, name), (uint32_t)sizeof(((struct opaque_census_ast_Type *)0)->name),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"args", (uint32_t)offsetof(struct opaque_census_ast_Type, args), (uint32_t)sizeof(((struct opaque_census_ast_Type *)0)->args),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Type *)0)->args.items), &opaque_census_shape_ast_Type, NULL, NULL},
    {"extents", (uint32_t)offsetof(struct opaque_census_ast_Type, extents), (uint32_t)sizeof(((struct opaque_census_ast_Type *)0)->extents),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, (uint32_t)sizeof(*((struct opaque_census_ast_Type *)0)->extents.items), NULL, &opaque_census_sum_ast_Expr, NULL},
    {"errors", (uint32_t)offsetof(struct opaque_census_ast_Type, errors), (uint32_t)sizeof(((struct opaque_census_ast_Type *)0)->errors),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Type *)0)->errors.items), &opaque_census_shape_ast_Type, NULL, NULL},
    {"qualifier", (uint32_t)offsetof(struct opaque_census_ast_Type, qualifier), (uint32_t)sizeof(((struct opaque_census_ast_Type *)0)->qualifier),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Type *)0)->qualifier.items), &opaque_census_shape_ast_Type, NULL, NULL},
    {"is_func", (uint32_t)offsetof(struct opaque_census_ast_Type, is_func), (uint32_t)sizeof(((struct opaque_census_ast_Type *)0)->is_func),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"func_ret", (uint32_t)offsetof(struct opaque_census_ast_Type, func_ret), (uint32_t)sizeof(((struct opaque_census_ast_Type *)0)->func_ret),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Type *)0)->func_ret.items), &opaque_census_shape_ast_Type, NULL, NULL},
    {"is_shared", (uint32_t)offsetof(struct opaque_census_ast_Type, is_shared), (uint32_t)sizeof(((struct opaque_census_ast_Type *)0)->is_shared),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"nullable", (uint32_t)offsetof(struct opaque_census_ast_Type, nullable), (uint32_t)sizeof(((struct opaque_census_ast_Type *)0)->nullable),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Type = {"ast.Type", (uint32_t)sizeof(struct opaque_census_ast_Type), (uint32_t)_Alignof(struct opaque_census_ast_Type), 9, opaque_census_ast_Type___I___fields};

static const velo_export_field_t opaque_census_ast_Ident___I___fields[] = {
    {"name", (uint32_t)offsetof(struct opaque_census_ast_Ident, name), (uint32_t)sizeof(((struct opaque_census_ast_Ident *)0)->name),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Ident, pos), (uint32_t)sizeof(((struct opaque_census_ast_Ident *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Ident *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
    {"builtin", (uint32_t)offsetof(struct opaque_census_ast_Ident, builtin), (uint32_t)sizeof(((struct opaque_census_ast_Ident *)0)->builtin),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Ident = {"ast.Ident", (uint32_t)sizeof(struct opaque_census_ast_Ident), (uint32_t)_Alignof(struct opaque_census_ast_Ident), 3, opaque_census_ast_Ident___I___fields};

static const velo_export_field_t opaque_census_ast_Int___I___fields[] = {
    {"text", (uint32_t)offsetof(struct opaque_census_ast_Int, text), (uint32_t)sizeof(((struct opaque_census_ast_Int *)0)->text),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Int, pos), (uint32_t)sizeof(((struct opaque_census_ast_Int *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Int *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Int = {"ast.Int", (uint32_t)sizeof(struct opaque_census_ast_Int), (uint32_t)_Alignof(struct opaque_census_ast_Int), 2, opaque_census_ast_Int___I___fields};

static const velo_export_field_t opaque_census_ast_Float___I___fields[] = {
    {"text", (uint32_t)offsetof(struct opaque_census_ast_Float, text), (uint32_t)sizeof(((struct opaque_census_ast_Float *)0)->text),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Float, pos), (uint32_t)sizeof(((struct opaque_census_ast_Float *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Float *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Float = {"ast.Float", (uint32_t)sizeof(struct opaque_census_ast_Float), (uint32_t)_Alignof(struct opaque_census_ast_Float), 2, opaque_census_ast_Float___I___fields};

static const velo_export_field_t opaque_census_ast_Str___I___fields[] = {
    {"text", (uint32_t)offsetof(struct opaque_census_ast_Str, text), (uint32_t)sizeof(((struct opaque_census_ast_Str *)0)->text),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Str, pos), (uint32_t)sizeof(((struct opaque_census_ast_Str *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Str *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Str = {"ast.Str", (uint32_t)sizeof(struct opaque_census_ast_Str), (uint32_t)_Alignof(struct opaque_census_ast_Str), 2, opaque_census_ast_Str___I___fields};

static const velo_export_field_t opaque_census_ast_Bool___I___fields[] = {
    {"value", (uint32_t)offsetof(struct opaque_census_ast_Bool, value), (uint32_t)sizeof(((struct opaque_census_ast_Bool *)0)->value),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Bool, pos), (uint32_t)sizeof(((struct opaque_census_ast_Bool *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Bool *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Bool = {"ast.Bool", (uint32_t)sizeof(struct opaque_census_ast_Bool), (uint32_t)_Alignof(struct opaque_census_ast_Bool), 2, opaque_census_ast_Bool___I___fields};

static const velo_export_field_t opaque_census_ast_NoneLit___I___fields[] = {
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_NoneLit, pos), (uint32_t)sizeof(((struct opaque_census_ast_NoneLit *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_NoneLit *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_NoneLit = {"ast.NoneLit", (uint32_t)sizeof(struct opaque_census_ast_NoneLit), (uint32_t)_Alignof(struct opaque_census_ast_NoneLit), 1, opaque_census_ast_NoneLit___I___fields};

static const velo_export_field_t opaque_census_ast_Char___I___fields[] = {
    {"text", (uint32_t)offsetof(struct opaque_census_ast_Char, text), (uint32_t)sizeof(((struct opaque_census_ast_Char *)0)->text),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Char, pos), (uint32_t)sizeof(((struct opaque_census_ast_Char *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Char *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Char = {"ast.Char", (uint32_t)sizeof(struct opaque_census_ast_Char), (uint32_t)_Alignof(struct opaque_census_ast_Char), 2, opaque_census_ast_Char___I___fields};

static const velo_export_field_t opaque_census_ast_Bytes___I___fields[] = {
    {"text", (uint32_t)offsetof(struct opaque_census_ast_Bytes, text), (uint32_t)sizeof(((struct opaque_census_ast_Bytes *)0)->text),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Bytes, pos), (uint32_t)sizeof(((struct opaque_census_ast_Bytes *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Bytes *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Bytes = {"ast.Bytes", (uint32_t)sizeof(struct opaque_census_ast_Bytes), (uint32_t)_Alignof(struct opaque_census_ast_Bytes), 2, opaque_census_ast_Bytes___I___fields};

static const velo_export_field_t opaque_census_ast_Duration___I___fields[] = {
    {"text", (uint32_t)offsetof(struct opaque_census_ast_Duration, text), (uint32_t)sizeof(((struct opaque_census_ast_Duration *)0)->text),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Duration, pos), (uint32_t)sizeof(((struct opaque_census_ast_Duration *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Duration *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Duration = {"ast.Duration", (uint32_t)sizeof(struct opaque_census_ast_Duration), (uint32_t)_Alignof(struct opaque_census_ast_Duration), 2, opaque_census_ast_Duration___I___fields};

static const velo_export_field_t opaque_census_ast_Binary___I___fields[] = {
    {"op", (uint32_t)offsetof(struct opaque_census_ast_Binary, op), (uint32_t)sizeof(((struct opaque_census_ast_Binary *)0)->op),
     VELO_EXPORT_KIND_ENUM, 0, 0, NULL, NULL, &opaque_census_ast_BinOp___I___enum},
    {"lhs", (uint32_t)offsetof(struct opaque_census_ast_Binary, lhs), (uint32_t)sizeof(((struct opaque_census_ast_Binary *)0)->lhs),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"rhs", (uint32_t)offsetof(struct opaque_census_ast_Binary, rhs), (uint32_t)sizeof(((struct opaque_census_ast_Binary *)0)->rhs),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Binary, pos), (uint32_t)sizeof(((struct opaque_census_ast_Binary *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Binary *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Binary = {"ast.Binary", (uint32_t)sizeof(struct opaque_census_ast_Binary), (uint32_t)_Alignof(struct opaque_census_ast_Binary), 4, opaque_census_ast_Binary___I___fields};

static const velo_export_field_t opaque_census_ast_Unary___I___fields[] = {
    {"op", (uint32_t)offsetof(struct opaque_census_ast_Unary, op), (uint32_t)sizeof(((struct opaque_census_ast_Unary *)0)->op),
     VELO_EXPORT_KIND_ENUM, 0, 0, NULL, NULL, &opaque_census_ast_UnOp___I___enum},
    {"operand", (uint32_t)offsetof(struct opaque_census_ast_Unary, operand), (uint32_t)sizeof(((struct opaque_census_ast_Unary *)0)->operand),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Unary, pos), (uint32_t)sizeof(((struct opaque_census_ast_Unary *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Unary *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Unary = {"ast.Unary", (uint32_t)sizeof(struct opaque_census_ast_Unary), (uint32_t)_Alignof(struct opaque_census_ast_Unary), 3, opaque_census_ast_Unary___I___fields};

static const velo_export_field_t opaque_census_ast_KwArg___I___fields[] = {
    {"name", (uint32_t)offsetof(struct opaque_census_ast_KwArg, name), (uint32_t)sizeof(((struct opaque_census_ast_KwArg *)0)->name),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"value", (uint32_t)offsetof(struct opaque_census_ast_KwArg, value), (uint32_t)sizeof(((struct opaque_census_ast_KwArg *)0)->value),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_KwArg = {"ast.KwArg", (uint32_t)sizeof(struct opaque_census_ast_KwArg), (uint32_t)_Alignof(struct opaque_census_ast_KwArg), 2, opaque_census_ast_KwArg___I___fields};

static const velo_export_field_t opaque_census_ast_Call___I___fields[] = {
    {"callee", (uint32_t)offsetof(struct opaque_census_ast_Call, callee), (uint32_t)sizeof(((struct opaque_census_ast_Call *)0)->callee),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"args", (uint32_t)offsetof(struct opaque_census_ast_Call, args), (uint32_t)sizeof(((struct opaque_census_ast_Call *)0)->args),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, (uint32_t)sizeof(*((struct opaque_census_ast_Call *)0)->args.items), NULL, &opaque_census_sum_ast_Expr, NULL},
    {"kwargs", (uint32_t)offsetof(struct opaque_census_ast_Call, kwargs), (uint32_t)sizeof(((struct opaque_census_ast_Call *)0)->kwargs),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Call *)0)->kwargs.items), &opaque_census_shape_ast_KwArg, NULL, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Call, pos), (uint32_t)sizeof(((struct opaque_census_ast_Call *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Call *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Call = {"ast.Call", (uint32_t)sizeof(struct opaque_census_ast_Call), (uint32_t)_Alignof(struct opaque_census_ast_Call), 4, opaque_census_ast_Call___I___fields};

static const velo_export_field_t opaque_census_ast_Attr___I___fields[] = {
    {"base", (uint32_t)offsetof(struct opaque_census_ast_Attr, base), (uint32_t)sizeof(((struct opaque_census_ast_Attr *)0)->base),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"name", (uint32_t)offsetof(struct opaque_census_ast_Attr, name), (uint32_t)sizeof(((struct opaque_census_ast_Attr *)0)->name),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Attr, pos), (uint32_t)sizeof(((struct opaque_census_ast_Attr *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Attr *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Attr = {"ast.Attr", (uint32_t)sizeof(struct opaque_census_ast_Attr), (uint32_t)_Alignof(struct opaque_census_ast_Attr), 3, opaque_census_ast_Attr___I___fields};

static const velo_export_field_t opaque_census_ast_Index___I___fields[] = {
    {"base", (uint32_t)offsetof(struct opaque_census_ast_Index, base), (uint32_t)sizeof(((struct opaque_census_ast_Index *)0)->base),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"index", (uint32_t)offsetof(struct opaque_census_ast_Index, index), (uint32_t)sizeof(((struct opaque_census_ast_Index *)0)->index),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Index, pos), (uint32_t)sizeof(((struct opaque_census_ast_Index *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Index *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Index = {"ast.Index", (uint32_t)sizeof(struct opaque_census_ast_Index), (uint32_t)_Alignof(struct opaque_census_ast_Index), 3, opaque_census_ast_Index___I___fields};

static const velo_export_field_t opaque_census_ast_MultiIndex___I___fields[] = {
    {"base", (uint32_t)offsetof(struct opaque_census_ast_MultiIndex, base), (uint32_t)sizeof(((struct opaque_census_ast_MultiIndex *)0)->base),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"indices", (uint32_t)offsetof(struct opaque_census_ast_MultiIndex, indices), (uint32_t)sizeof(((struct opaque_census_ast_MultiIndex *)0)->indices),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, (uint32_t)sizeof(*((struct opaque_census_ast_MultiIndex *)0)->indices.items), NULL, &opaque_census_sum_ast_Expr, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_MultiIndex, pos), (uint32_t)sizeof(((struct opaque_census_ast_MultiIndex *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_MultiIndex *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_MultiIndex = {"ast.MultiIndex", (uint32_t)sizeof(struct opaque_census_ast_MultiIndex), (uint32_t)_Alignof(struct opaque_census_ast_MultiIndex), 3, opaque_census_ast_MultiIndex___I___fields};

static const velo_export_field_t opaque_census_ast_Propagate___I___fields[] = {
    {"value", (uint32_t)offsetof(struct opaque_census_ast_Propagate, value), (uint32_t)sizeof(((struct opaque_census_ast_Propagate *)0)->value),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Propagate, pos), (uint32_t)sizeof(((struct opaque_census_ast_Propagate *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Propagate *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Propagate = {"ast.Propagate", (uint32_t)sizeof(struct opaque_census_ast_Propagate), (uint32_t)_Alignof(struct opaque_census_ast_Propagate), 2, opaque_census_ast_Propagate___I___fields};

static const velo_export_field_t opaque_census_ast_ListLit___I___fields[] = {
    {"elements", (uint32_t)offsetof(struct opaque_census_ast_ListLit, elements), (uint32_t)sizeof(((struct opaque_census_ast_ListLit *)0)->elements),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, (uint32_t)sizeof(*((struct opaque_census_ast_ListLit *)0)->elements.items), NULL, &opaque_census_sum_ast_Expr, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_ListLit, pos), (uint32_t)sizeof(((struct opaque_census_ast_ListLit *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_ListLit *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_ListLit = {"ast.ListLit", (uint32_t)sizeof(struct opaque_census_ast_ListLit), (uint32_t)_Alignof(struct opaque_census_ast_ListLit), 2, opaque_census_ast_ListLit___I___fields};

static const velo_export_field_t opaque_census_ast_TupleLit___I___fields[] = {
    {"elements", (uint32_t)offsetof(struct opaque_census_ast_TupleLit, elements), (uint32_t)sizeof(((struct opaque_census_ast_TupleLit *)0)->elements),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, (uint32_t)sizeof(*((struct opaque_census_ast_TupleLit *)0)->elements.items), NULL, &opaque_census_sum_ast_Expr, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_TupleLit, pos), (uint32_t)sizeof(((struct opaque_census_ast_TupleLit *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_TupleLit *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_TupleLit = {"ast.TupleLit", (uint32_t)sizeof(struct opaque_census_ast_TupleLit), (uint32_t)_Alignof(struct opaque_census_ast_TupleLit), 2, opaque_census_ast_TupleLit___I___fields};

static const velo_export_field_t opaque_census_ast_SetLit___I___fields[] = {
    {"elements", (uint32_t)offsetof(struct opaque_census_ast_SetLit, elements), (uint32_t)sizeof(((struct opaque_census_ast_SetLit *)0)->elements),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, (uint32_t)sizeof(*((struct opaque_census_ast_SetLit *)0)->elements.items), NULL, &opaque_census_sum_ast_Expr, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_SetLit, pos), (uint32_t)sizeof(((struct opaque_census_ast_SetLit *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_SetLit *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_SetLit = {"ast.SetLit", (uint32_t)sizeof(struct opaque_census_ast_SetLit), (uint32_t)_Alignof(struct opaque_census_ast_SetLit), 2, opaque_census_ast_SetLit___I___fields};

static const velo_export_field_t opaque_census_ast_DictLit___I___fields[] = {
    {"keys", (uint32_t)offsetof(struct opaque_census_ast_DictLit, keys), (uint32_t)sizeof(((struct opaque_census_ast_DictLit *)0)->keys),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, (uint32_t)sizeof(*((struct opaque_census_ast_DictLit *)0)->keys.items), NULL, &opaque_census_sum_ast_Expr, NULL},
    {"values", (uint32_t)offsetof(struct opaque_census_ast_DictLit, values), (uint32_t)sizeof(((struct opaque_census_ast_DictLit *)0)->values),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, (uint32_t)sizeof(*((struct opaque_census_ast_DictLit *)0)->values.items), NULL, &opaque_census_sum_ast_Expr, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_DictLit, pos), (uint32_t)sizeof(((struct opaque_census_ast_DictLit *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_DictLit *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_DictLit = {"ast.DictLit", (uint32_t)sizeof(struct opaque_census_ast_DictLit), (uint32_t)_Alignof(struct opaque_census_ast_DictLit), 3, opaque_census_ast_DictLit___I___fields};

static const velo_export_field_t opaque_census_ast_Cond___I___fields[] = {
    {"cond", (uint32_t)offsetof(struct opaque_census_ast_Cond, cond), (uint32_t)sizeof(((struct opaque_census_ast_Cond *)0)->cond),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"then_expr", (uint32_t)offsetof(struct opaque_census_ast_Cond, then_expr), (uint32_t)sizeof(((struct opaque_census_ast_Cond *)0)->then_expr),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"else_expr", (uint32_t)offsetof(struct opaque_census_ast_Cond, else_expr), (uint32_t)sizeof(((struct opaque_census_ast_Cond *)0)->else_expr),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Cond, pos), (uint32_t)sizeof(((struct opaque_census_ast_Cond *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Cond *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Cond = {"ast.Cond", (uint32_t)sizeof(struct opaque_census_ast_Cond), (uint32_t)_Alignof(struct opaque_census_ast_Cond), 4, opaque_census_ast_Cond___I___fields};

static const velo_export_field_t opaque_census_ast_Slice___I___fields[] = {
    {"base", (uint32_t)offsetof(struct opaque_census_ast_Slice, base), (uint32_t)sizeof(((struct opaque_census_ast_Slice *)0)->base),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"has_start", (uint32_t)offsetof(struct opaque_census_ast_Slice, has_start), (uint32_t)sizeof(((struct opaque_census_ast_Slice *)0)->has_start),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"start", (uint32_t)offsetof(struct opaque_census_ast_Slice, start), (uint32_t)sizeof(((struct opaque_census_ast_Slice *)0)->start),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"has_stop", (uint32_t)offsetof(struct opaque_census_ast_Slice, has_stop), (uint32_t)sizeof(((struct opaque_census_ast_Slice *)0)->has_stop),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"stop", (uint32_t)offsetof(struct opaque_census_ast_Slice, stop), (uint32_t)sizeof(((struct opaque_census_ast_Slice *)0)->stop),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"has_step", (uint32_t)offsetof(struct opaque_census_ast_Slice, has_step), (uint32_t)sizeof(((struct opaque_census_ast_Slice *)0)->has_step),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"step", (uint32_t)offsetof(struct opaque_census_ast_Slice, step), (uint32_t)sizeof(((struct opaque_census_ast_Slice *)0)->step),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Slice, pos), (uint32_t)sizeof(((struct opaque_census_ast_Slice *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Slice *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Slice = {"ast.Slice", (uint32_t)sizeof(struct opaque_census_ast_Slice), (uint32_t)_Alignof(struct opaque_census_ast_Slice), 8, opaque_census_ast_Slice___I___fields};

static const velo_export_field_t opaque_census_ast_Opaque___I___fields[] = {
    {"handle", (uint32_t)offsetof(struct opaque_census_ast_Opaque, handle), (uint32_t)sizeof(((struct opaque_census_ast_Opaque *)0)->handle),
     VELO_EXPORT_KIND_INT, 0, 0, NULL, NULL, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Opaque, pos), (uint32_t)sizeof(((struct opaque_census_ast_Opaque *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Opaque *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Opaque = {"ast.Opaque", (uint32_t)sizeof(struct opaque_census_ast_Opaque), (uint32_t)_Alignof(struct opaque_census_ast_Opaque), 2, opaque_census_ast_Opaque___I___fields};

static const velo_export_field_t opaque_census_ast_Let___I___fields[] = {
    {"name", (uint32_t)offsetof(struct opaque_census_ast_Let, name), (uint32_t)sizeof(((struct opaque_census_ast_Let *)0)->name),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"mutable", (uint32_t)offsetof(struct opaque_census_ast_Let, mutable), (uint32_t)sizeof(((struct opaque_census_ast_Let *)0)->mutable),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"has_type", (uint32_t)offsetof(struct opaque_census_ast_Let, has_type), (uint32_t)sizeof(((struct opaque_census_ast_Let *)0)->has_type),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"type_ann", (uint32_t)offsetof(struct opaque_census_ast_Let, type_ann), (uint32_t)sizeof(((struct opaque_census_ast_Let *)0)->type_ann),
     VELO_EXPORT_KIND_STRUCT, 0, 0, &opaque_census_shape_ast_Type, NULL, NULL},
    {"has_init", (uint32_t)offsetof(struct opaque_census_ast_Let, has_init), (uint32_t)sizeof(((struct opaque_census_ast_Let *)0)->has_init),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"init", (uint32_t)offsetof(struct opaque_census_ast_Let, init), (uint32_t)sizeof(((struct opaque_census_ast_Let *)0)->init),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Let, pos), (uint32_t)sizeof(((struct opaque_census_ast_Let *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Let *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Let = {"ast.Let", (uint32_t)sizeof(struct opaque_census_ast_Let), (uint32_t)_Alignof(struct opaque_census_ast_Let), 7, opaque_census_ast_Let___I___fields};

static const velo_export_field_t opaque_census_ast_Assign___I___fields[] = {
    {"target", (uint32_t)offsetof(struct opaque_census_ast_Assign, target), (uint32_t)sizeof(((struct opaque_census_ast_Assign *)0)->target),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"op", (uint32_t)offsetof(struct opaque_census_ast_Assign, op), (uint32_t)sizeof(((struct opaque_census_ast_Assign *)0)->op),
     VELO_EXPORT_KIND_ENUM, 0, 0, NULL, NULL, &opaque_census_ast_AssignOp___I___enum},
    {"value", (uint32_t)offsetof(struct opaque_census_ast_Assign, value), (uint32_t)sizeof(((struct opaque_census_ast_Assign *)0)->value),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Assign, pos), (uint32_t)sizeof(((struct opaque_census_ast_Assign *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Assign *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Assign = {"ast.Assign", (uint32_t)sizeof(struct opaque_census_ast_Assign), (uint32_t)_Alignof(struct opaque_census_ast_Assign), 4, opaque_census_ast_Assign___I___fields};

static const velo_export_field_t opaque_census_ast_ExprStmt___I___fields[] = {
    {"value", (uint32_t)offsetof(struct opaque_census_ast_ExprStmt, value), (uint32_t)sizeof(((struct opaque_census_ast_ExprStmt *)0)->value),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_ExprStmt, pos), (uint32_t)sizeof(((struct opaque_census_ast_ExprStmt *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_ExprStmt *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_ExprStmt = {"ast.ExprStmt", (uint32_t)sizeof(struct opaque_census_ast_ExprStmt), (uint32_t)_Alignof(struct opaque_census_ast_ExprStmt), 2, opaque_census_ast_ExprStmt___I___fields};

static const velo_export_field_t opaque_census_ast_Return___I___fields[] = {
    {"has_value", (uint32_t)offsetof(struct opaque_census_ast_Return, has_value), (uint32_t)sizeof(((struct opaque_census_ast_Return *)0)->has_value),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"value", (uint32_t)offsetof(struct opaque_census_ast_Return, value), (uint32_t)sizeof(((struct opaque_census_ast_Return *)0)->value),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Return, pos), (uint32_t)sizeof(((struct opaque_census_ast_Return *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Return *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Return = {"ast.Return", (uint32_t)sizeof(struct opaque_census_ast_Return), (uint32_t)_Alignof(struct opaque_census_ast_Return), 3, opaque_census_ast_Return___I___fields};

static const velo_export_field_t opaque_census_ast_Fail___I___fields[] = {
    {"value", (uint32_t)offsetof(struct opaque_census_ast_Fail, value), (uint32_t)sizeof(((struct opaque_census_ast_Fail *)0)->value),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Fail, pos), (uint32_t)sizeof(((struct opaque_census_ast_Fail *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Fail *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Fail = {"ast.Fail", (uint32_t)sizeof(struct opaque_census_ast_Fail), (uint32_t)_Alignof(struct opaque_census_ast_Fail), 2, opaque_census_ast_Fail___I___fields};

static const velo_export_field_t opaque_census_ast_If___I___fields[] = {
    {"cond", (uint32_t)offsetof(struct opaque_census_ast_If, cond), (uint32_t)sizeof(((struct opaque_census_ast_If *)0)->cond),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"then_body", (uint32_t)offsetof(struct opaque_census_ast_If, then_body), (uint32_t)sizeof(((struct opaque_census_ast_If *)0)->then_body),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, (uint32_t)sizeof(*((struct opaque_census_ast_If *)0)->then_body.items), NULL, &opaque_census_sum_ast_Stmt, NULL},
    {"else_body", (uint32_t)offsetof(struct opaque_census_ast_If, else_body), (uint32_t)sizeof(((struct opaque_census_ast_If *)0)->else_body),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, (uint32_t)sizeof(*((struct opaque_census_ast_If *)0)->else_body.items), NULL, &opaque_census_sum_ast_Stmt, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_If, pos), (uint32_t)sizeof(((struct opaque_census_ast_If *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_If *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_If = {"ast.If", (uint32_t)sizeof(struct opaque_census_ast_If), (uint32_t)_Alignof(struct opaque_census_ast_If), 4, opaque_census_ast_If___I___fields};

static const velo_export_field_t opaque_census_ast_While___I___fields[] = {
    {"cond", (uint32_t)offsetof(struct opaque_census_ast_While, cond), (uint32_t)sizeof(((struct opaque_census_ast_While *)0)->cond),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"body", (uint32_t)offsetof(struct opaque_census_ast_While, body), (uint32_t)sizeof(((struct opaque_census_ast_While *)0)->body),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, (uint32_t)sizeof(*((struct opaque_census_ast_While *)0)->body.items), NULL, &opaque_census_sum_ast_Stmt, NULL},
    {"has_label", (uint32_t)offsetof(struct opaque_census_ast_While, has_label), (uint32_t)sizeof(((struct opaque_census_ast_While *)0)->has_label),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"label", (uint32_t)offsetof(struct opaque_census_ast_While, label), (uint32_t)sizeof(((struct opaque_census_ast_While *)0)->label),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"is_coop", (uint32_t)offsetof(struct opaque_census_ast_While, is_coop), (uint32_t)sizeof(((struct opaque_census_ast_While *)0)->is_coop),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_While, pos), (uint32_t)sizeof(((struct opaque_census_ast_While *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_While *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_While = {"ast.While", (uint32_t)sizeof(struct opaque_census_ast_While), (uint32_t)_Alignof(struct opaque_census_ast_While), 6, opaque_census_ast_While___I___fields};

static const velo_export_field_t opaque_census_ast_For___I___fields[] = {
    {"var_name", (uint32_t)offsetof(struct opaque_census_ast_For, var_name), (uint32_t)sizeof(((struct opaque_census_ast_For *)0)->var_name),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"has_type", (uint32_t)offsetof(struct opaque_census_ast_For, has_type), (uint32_t)sizeof(((struct opaque_census_ast_For *)0)->has_type),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"var_type", (uint32_t)offsetof(struct opaque_census_ast_For, var_type), (uint32_t)sizeof(((struct opaque_census_ast_For *)0)->var_type),
     VELO_EXPORT_KIND_STRUCT, 0, 0, &opaque_census_shape_ast_Type, NULL, NULL},
    {"iterable", (uint32_t)offsetof(struct opaque_census_ast_For, iterable), (uint32_t)sizeof(((struct opaque_census_ast_For *)0)->iterable),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"body", (uint32_t)offsetof(struct opaque_census_ast_For, body), (uint32_t)sizeof(((struct opaque_census_ast_For *)0)->body),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, (uint32_t)sizeof(*((struct opaque_census_ast_For *)0)->body.items), NULL, &opaque_census_sum_ast_Stmt, NULL},
    {"has_label", (uint32_t)offsetof(struct opaque_census_ast_For, has_label), (uint32_t)sizeof(((struct opaque_census_ast_For *)0)->has_label),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"label", (uint32_t)offsetof(struct opaque_census_ast_For, label), (uint32_t)sizeof(((struct opaque_census_ast_For *)0)->label),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"is_coop", (uint32_t)offsetof(struct opaque_census_ast_For, is_coop), (uint32_t)sizeof(((struct opaque_census_ast_For *)0)->is_coop),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_For, pos), (uint32_t)sizeof(((struct opaque_census_ast_For *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_For *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_For = {"ast.For", (uint32_t)sizeof(struct opaque_census_ast_For), (uint32_t)_Alignof(struct opaque_census_ast_For), 9, opaque_census_ast_For___I___fields};

static const velo_export_field_t opaque_census_ast_Block___I___fields[] = {
    {"body", (uint32_t)offsetof(struct opaque_census_ast_Block, body), (uint32_t)sizeof(((struct opaque_census_ast_Block *)0)->body),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, (uint32_t)sizeof(*((struct opaque_census_ast_Block *)0)->body.items), NULL, &opaque_census_sum_ast_Stmt, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Block, pos), (uint32_t)sizeof(((struct opaque_census_ast_Block *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Block *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Block = {"ast.Block", (uint32_t)sizeof(struct opaque_census_ast_Block), (uint32_t)_Alignof(struct opaque_census_ast_Block), 2, opaque_census_ast_Block___I___fields};

static const velo_export_field_t opaque_census_ast_Pass___I___fields[] = {
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Pass, pos), (uint32_t)sizeof(((struct opaque_census_ast_Pass *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Pass *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Pass = {"ast.Pass", (uint32_t)sizeof(struct opaque_census_ast_Pass), (uint32_t)_Alignof(struct opaque_census_ast_Pass), 1, opaque_census_ast_Pass___I___fields};

static const velo_export_field_t opaque_census_ast_Break___I___fields[] = {
    {"has_label", (uint32_t)offsetof(struct opaque_census_ast_Break, has_label), (uint32_t)sizeof(((struct opaque_census_ast_Break *)0)->has_label),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"label", (uint32_t)offsetof(struct opaque_census_ast_Break, label), (uint32_t)sizeof(((struct opaque_census_ast_Break *)0)->label),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Break, pos), (uint32_t)sizeof(((struct opaque_census_ast_Break *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Break *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Break = {"ast.Break", (uint32_t)sizeof(struct opaque_census_ast_Break), (uint32_t)_Alignof(struct opaque_census_ast_Break), 3, opaque_census_ast_Break___I___fields};

static const velo_export_field_t opaque_census_ast_Continue___I___fields[] = {
    {"has_label", (uint32_t)offsetof(struct opaque_census_ast_Continue, has_label), (uint32_t)sizeof(((struct opaque_census_ast_Continue *)0)->has_label),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"label", (uint32_t)offsetof(struct opaque_census_ast_Continue, label), (uint32_t)sizeof(((struct opaque_census_ast_Continue *)0)->label),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Continue, pos), (uint32_t)sizeof(((struct opaque_census_ast_Continue *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Continue *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Continue = {"ast.Continue", (uint32_t)sizeof(struct opaque_census_ast_Continue), (uint32_t)_Alignof(struct opaque_census_ast_Continue), 3, opaque_census_ast_Continue___I___fields};

static const velo_export_field_t opaque_census_ast_Sleep___I___fields[] = {
    {"duration", (uint32_t)offsetof(struct opaque_census_ast_Sleep, duration), (uint32_t)sizeof(((struct opaque_census_ast_Sleep *)0)->duration),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Sleep, pos), (uint32_t)sizeof(((struct opaque_census_ast_Sleep *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Sleep *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Sleep = {"ast.Sleep", (uint32_t)sizeof(struct opaque_census_ast_Sleep), (uint32_t)_Alignof(struct opaque_census_ast_Sleep), 2, opaque_census_ast_Sleep___I___fields};

static const velo_export_field_t opaque_census_ast_Defer___I___fields[] = {
    {"body", (uint32_t)offsetof(struct opaque_census_ast_Defer, body), (uint32_t)sizeof(((struct opaque_census_ast_Defer *)0)->body),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, (uint32_t)sizeof(*((struct opaque_census_ast_Defer *)0)->body.items), NULL, &opaque_census_sum_ast_Stmt, NULL},
    {"on_error_only", (uint32_t)offsetof(struct opaque_census_ast_Defer, on_error_only), (uint32_t)sizeof(((struct opaque_census_ast_Defer *)0)->on_error_only),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Defer, pos), (uint32_t)sizeof(((struct opaque_census_ast_Defer *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Defer *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Defer = {"ast.Defer", (uint32_t)sizeof(struct opaque_census_ast_Defer), (uint32_t)_Alignof(struct opaque_census_ast_Defer), 3, opaque_census_ast_Defer___I___fields};

static const velo_export_field_t opaque_census_ast_With___I___fields[] = {
    {"name", (uint32_t)offsetof(struct opaque_census_ast_With, name), (uint32_t)sizeof(((struct opaque_census_ast_With *)0)->name),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"has_deadline", (uint32_t)offsetof(struct opaque_census_ast_With, has_deadline), (uint32_t)sizeof(((struct opaque_census_ast_With *)0)->has_deadline),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"deadline", (uint32_t)offsetof(struct opaque_census_ast_With, deadline), (uint32_t)sizeof(((struct opaque_census_ast_With *)0)->deadline),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"has_isolate", (uint32_t)offsetof(struct opaque_census_ast_With, has_isolate), (uint32_t)sizeof(((struct opaque_census_ast_With *)0)->has_isolate),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"isolate", (uint32_t)offsetof(struct opaque_census_ast_With, isolate), (uint32_t)sizeof(((struct opaque_census_ast_With *)0)->isolate),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"body", (uint32_t)offsetof(struct opaque_census_ast_With, body), (uint32_t)sizeof(((struct opaque_census_ast_With *)0)->body),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, (uint32_t)sizeof(*((struct opaque_census_ast_With *)0)->body.items), NULL, &opaque_census_sum_ast_Stmt, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_With, pos), (uint32_t)sizeof(((struct opaque_census_ast_With *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_With *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_With = {"ast.With", (uint32_t)sizeof(struct opaque_census_ast_With), (uint32_t)_Alignof(struct opaque_census_ast_With), 7, opaque_census_ast_With___I___fields};

static const velo_export_field_t opaque_census_ast_Pattern___I___fields[] = {
    {"kind", (uint32_t)offsetof(struct opaque_census_ast_Pattern, kind), (uint32_t)sizeof(((struct opaque_census_ast_Pattern *)0)->kind),
     VELO_EXPORT_KIND_ENUM, 0, 0, NULL, NULL, &opaque_census_ast_PatKind___I___enum},
    {"name", (uint32_t)offsetof(struct opaque_census_ast_Pattern, name), (uint32_t)sizeof(((struct opaque_census_ast_Pattern *)0)->name),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"literal", (uint32_t)offsetof(struct opaque_census_ast_Pattern, literal), (uint32_t)sizeof(((struct opaque_census_ast_Pattern *)0)->literal),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, (uint32_t)sizeof(*((struct opaque_census_ast_Pattern *)0)->literal.items), NULL, &opaque_census_sum_ast_Expr, NULL},
    {"subpatterns", (uint32_t)offsetof(struct opaque_census_ast_Pattern, subpatterns), (uint32_t)sizeof(((struct opaque_census_ast_Pattern *)0)->subpatterns),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Pattern *)0)->subpatterns.items), &opaque_census_shape_ast_Pattern, NULL, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Pattern, pos), (uint32_t)sizeof(((struct opaque_census_ast_Pattern *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Pattern *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Pattern = {"ast.Pattern", (uint32_t)sizeof(struct opaque_census_ast_Pattern), (uint32_t)_Alignof(struct opaque_census_ast_Pattern), 5, opaque_census_ast_Pattern___I___fields};

static const velo_export_field_t opaque_census_ast_MatchArm___I___fields[] = {
    {"pattern", (uint32_t)offsetof(struct opaque_census_ast_MatchArm, pattern), (uint32_t)sizeof(((struct opaque_census_ast_MatchArm *)0)->pattern),
     VELO_EXPORT_KIND_STRUCT, 0, 0, &opaque_census_shape_ast_Pattern, NULL, NULL},
    {"has_guard", (uint32_t)offsetof(struct opaque_census_ast_MatchArm, has_guard), (uint32_t)sizeof(((struct opaque_census_ast_MatchArm *)0)->has_guard),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"guard", (uint32_t)offsetof(struct opaque_census_ast_MatchArm, guard), (uint32_t)sizeof(((struct opaque_census_ast_MatchArm *)0)->guard),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"body", (uint32_t)offsetof(struct opaque_census_ast_MatchArm, body), (uint32_t)sizeof(((struct opaque_census_ast_MatchArm *)0)->body),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, (uint32_t)sizeof(*((struct opaque_census_ast_MatchArm *)0)->body.items), NULL, &opaque_census_sum_ast_Stmt, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_MatchArm, pos), (uint32_t)sizeof(((struct opaque_census_ast_MatchArm *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_MatchArm *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_MatchArm = {"ast.MatchArm", (uint32_t)sizeof(struct opaque_census_ast_MatchArm), (uint32_t)_Alignof(struct opaque_census_ast_MatchArm), 5, opaque_census_ast_MatchArm___I___fields};

static const velo_export_field_t opaque_census_ast_Match___I___fields[] = {
    {"subject", (uint32_t)offsetof(struct opaque_census_ast_Match, subject), (uint32_t)sizeof(((struct opaque_census_ast_Match *)0)->subject),
     VELO_EXPORT_KIND_SUM, 0, 0, NULL, &opaque_census_sum_ast_Expr, NULL},
    {"arms", (uint32_t)offsetof(struct opaque_census_ast_Match, arms), (uint32_t)sizeof(((struct opaque_census_ast_Match *)0)->arms),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Match *)0)->arms.items), &opaque_census_shape_ast_MatchArm, NULL, NULL},
    {"pos", (uint32_t)offsetof(struct opaque_census_ast_Match, pos), (uint32_t)sizeof(((struct opaque_census_ast_Match *)0)->pos),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Match *)0)->pos.items), &opaque_census_shape_ast_SourcePos, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Match = {"ast.Match", (uint32_t)sizeof(struct opaque_census_ast_Match), (uint32_t)_Alignof(struct opaque_census_ast_Match), 3, opaque_census_ast_Match___I___fields};

static const velo_export_field_t opaque_census_ast_Param___I___fields[] = {
    {"name", (uint32_t)offsetof(struct opaque_census_ast_Param, name), (uint32_t)sizeof(((struct opaque_census_ast_Param *)0)->name),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"type_ann", (uint32_t)offsetof(struct opaque_census_ast_Param, type_ann), (uint32_t)sizeof(((struct opaque_census_ast_Param *)0)->type_ann),
     VELO_EXPORT_KIND_STRUCT, 0, 0, &opaque_census_shape_ast_Type, NULL, NULL},
    {"mutable", (uint32_t)offsetof(struct opaque_census_ast_Param, mutable), (uint32_t)sizeof(((struct opaque_census_ast_Param *)0)->mutable),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"keyword_only", (uint32_t)offsetof(struct opaque_census_ast_Param, keyword_only), (uint32_t)sizeof(((struct opaque_census_ast_Param *)0)->keyword_only),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"has_default", (uint32_t)offsetof(struct opaque_census_ast_Param, has_default), (uint32_t)sizeof(((struct opaque_census_ast_Param *)0)->has_default),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"is_vararg", (uint32_t)offsetof(struct opaque_census_ast_Param, is_vararg), (uint32_t)sizeof(((struct opaque_census_ast_Param *)0)->is_vararg),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"has_type", (uint32_t)offsetof(struct opaque_census_ast_Param, has_type), (uint32_t)sizeof(((struct opaque_census_ast_Param *)0)->has_type),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"positional_only", (uint32_t)offsetof(struct opaque_census_ast_Param, positional_only), (uint32_t)sizeof(((struct opaque_census_ast_Param *)0)->positional_only),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Param = {"ast.Param", (uint32_t)sizeof(struct opaque_census_ast_Param), (uint32_t)_Alignof(struct opaque_census_ast_Param), 8, opaque_census_ast_Param___I___fields};

static const velo_export_field_t opaque_census_ast_Meta___I___fields[] = {
    {"name", (uint32_t)offsetof(struct opaque_census_ast_Meta, name), (uint32_t)sizeof(((struct opaque_census_ast_Meta *)0)->name),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"args", (uint32_t)offsetof(struct opaque_census_ast_Meta, args), (uint32_t)sizeof(((struct opaque_census_ast_Meta *)0)->args),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, (uint32_t)sizeof(*((struct opaque_census_ast_Meta *)0)->args.items), NULL, &opaque_census_sum_ast_Expr, NULL},
    {"kwargs", (uint32_t)offsetof(struct opaque_census_ast_Meta, kwargs), (uint32_t)sizeof(((struct opaque_census_ast_Meta *)0)->kwargs),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_Meta *)0)->kwargs.items), &opaque_census_shape_ast_KwArg, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_Meta = {"ast.Meta", (uint32_t)sizeof(struct opaque_census_ast_Meta), (uint32_t)_Alignof(struct opaque_census_ast_Meta), 3, opaque_census_ast_Meta___I___fields};

static const velo_export_field_t opaque_census_ast_TaskDecl___I___fields[] = {
    {"name", (uint32_t)offsetof(struct opaque_census_ast_TaskDecl, name), (uint32_t)sizeof(((struct opaque_census_ast_TaskDecl *)0)->name),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"params", (uint32_t)offsetof(struct opaque_census_ast_TaskDecl, params), (uint32_t)sizeof(((struct opaque_census_ast_TaskDecl *)0)->params),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_TaskDecl *)0)->params.items), &opaque_census_shape_ast_Param, NULL, NULL},
    {"has_ret", (uint32_t)offsetof(struct opaque_census_ast_TaskDecl, has_ret), (uint32_t)sizeof(((struct opaque_census_ast_TaskDecl *)0)->has_ret),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"ret_type", (uint32_t)offsetof(struct opaque_census_ast_TaskDecl, ret_type), (uint32_t)sizeof(((struct opaque_census_ast_TaskDecl *)0)->ret_type),
     VELO_EXPORT_KIND_STRUCT, 0, 0, &opaque_census_shape_ast_Type, NULL, NULL},
    {"body", (uint32_t)offsetof(struct opaque_census_ast_TaskDecl, body), (uint32_t)sizeof(((struct opaque_census_ast_TaskDecl *)0)->body),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_SUM, (uint32_t)sizeof(*((struct opaque_census_ast_TaskDecl *)0)->body.items), NULL, &opaque_census_sum_ast_Stmt, NULL},
    {"doc", (uint32_t)offsetof(struct opaque_census_ast_TaskDecl, doc), (uint32_t)sizeof(((struct opaque_census_ast_TaskDecl *)0)->doc),
     VELO_EXPORT_KIND_STR, 0, 0, NULL, NULL, NULL},
    {"is_async", (uint32_t)offsetof(struct opaque_census_ast_TaskDecl, is_async), (uint32_t)sizeof(((struct opaque_census_ast_TaskDecl *)0)->is_async),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"has_body", (uint32_t)offsetof(struct opaque_census_ast_TaskDecl, has_body), (uint32_t)sizeof(((struct opaque_census_ast_TaskDecl *)0)->has_body),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"is_generator", (uint32_t)offsetof(struct opaque_census_ast_TaskDecl, is_generator), (uint32_t)sizeof(((struct opaque_census_ast_TaskDecl *)0)->is_generator),
     VELO_EXPORT_KIND_BOOL, 0, 0, NULL, NULL, NULL},
    {"metas", (uint32_t)offsetof(struct opaque_census_ast_TaskDecl, metas), (uint32_t)sizeof(((struct opaque_census_ast_TaskDecl *)0)->metas),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STRUCT, (uint32_t)sizeof(*((struct opaque_census_ast_TaskDecl *)0)->metas.items), &opaque_census_shape_ast_Meta, NULL, NULL},
    {"type_params", (uint32_t)offsetof(struct opaque_census_ast_TaskDecl, type_params), (uint32_t)sizeof(((struct opaque_census_ast_TaskDecl *)0)->type_params),
     VELO_EXPORT_KIND_LIST, VELO_EXPORT_KIND_STR, (uint32_t)sizeof(*((struct opaque_census_ast_TaskDecl *)0)->type_params.items), NULL, NULL, NULL},
};
const velo_export_shape_t opaque_census_shape_ast_TaskDecl = {"ast.TaskDecl", (uint32_t)sizeof(struct opaque_census_ast_TaskDecl), (uint32_t)_Alignof(struct opaque_census_ast_TaskDecl), 11, opaque_census_ast_TaskDecl___I___fields};

static const velo_export_shape_t *const opaque_census_ast_Expr___I___variants[] = {
    &opaque_census_shape_ast_Ident,
    &opaque_census_shape_ast_Int,
    &opaque_census_shape_ast_Float,
    &opaque_census_shape_ast_Str,
    &opaque_census_shape_ast_Bool,
    &opaque_census_shape_ast_NoneLit,
    &opaque_census_shape_ast_Char,
    &opaque_census_shape_ast_Bytes,
    &opaque_census_shape_ast_Duration,
    &opaque_census_shape_ast_Binary,
    &opaque_census_shape_ast_Unary,
    &opaque_census_shape_ast_Call,
    &opaque_census_shape_ast_Attr,
    &opaque_census_shape_ast_Index,
    &opaque_census_shape_ast_MultiIndex,
    &opaque_census_shape_ast_Propagate,
    &opaque_census_shape_ast_ListLit,
    &opaque_census_shape_ast_TupleLit,
    &opaque_census_shape_ast_SetLit,
    &opaque_census_shape_ast_DictLit,
    &opaque_census_shape_ast_Cond,
    &opaque_census_shape_ast_Slice,
    &opaque_census_shape_ast_Opaque,
};
const velo_export_sum_t opaque_census_sum_ast_Expr = {"ast.Expr", (uint32_t)sizeof(struct opaque_census_ast_Expr),
    (uint32_t)offsetof(struct opaque_census_ast_Expr, tag), (uint32_t)sizeof(((struct opaque_census_ast_Expr *)0)->tag),
    (uint32_t)offsetof(struct opaque_census_ast_Expr, as), 23, opaque_census_ast_Expr___I___variants};

static const velo_export_shape_t *const opaque_census_ast_Stmt___I___variants[] = {
    &opaque_census_shape_ast_Let,
    &opaque_census_shape_ast_Assign,
    &opaque_census_shape_ast_ExprStmt,
    &opaque_census_shape_ast_Return,
    &opaque_census_shape_ast_Fail,
    &opaque_census_shape_ast_If,
    &opaque_census_shape_ast_While,
    &opaque_census_shape_ast_For,
    &opaque_census_shape_ast_Block,
    &opaque_census_shape_ast_Pass,
    &opaque_census_shape_ast_Break,
    &opaque_census_shape_ast_Continue,
    &opaque_census_shape_ast_Sleep,
    &opaque_census_shape_ast_Defer,
    &opaque_census_shape_ast_With,
    &opaque_census_shape_ast_Match,
    &opaque_census_shape_ast_Opaque,
};
const velo_export_sum_t opaque_census_sum_ast_Stmt = {"ast.Stmt", (uint32_t)sizeof(struct opaque_census_ast_Stmt),
    (uint32_t)offsetof(struct opaque_census_ast_Stmt, tag), (uint32_t)sizeof(((struct opaque_census_ast_Stmt *)0)->tag),
    (uint32_t)offsetof(struct opaque_census_ast_Stmt, as), 17, opaque_census_ast_Stmt___I___variants};

/* The embedding context: what the driver's entry task struct used to
 * hold, with a lifetime the host controls. See <stem>_init below. */
static struct {
    bool velo__ready;
    bool velo__busy; /* a call is running: a re-entrant one is refused (DEC-X-10) */
    velo_arena_t velo__arena;
} velo__lib;

bool
opaque_census_init(void)
{
    if (velo__lib.velo__ready) {
        return true; /* idempotent */
    }
    velo_arena_init(&velo__lib.velo__arena, 0);
    velo__lib.velo__busy = false;
    velo__lib.velo__ready = true;
    return true;
}

void
opaque_census_fini(void)
{
    if (!velo__lib.velo__ready) {
        return; /* idempotent */
    }
    if (velo__lib.velo__busy) {
        return; /* re-entrant: an exported call is running (DEC-X-10) */
    }
    velo_arena_fini(&velo__lib.velo__arena);
    velo__lib.velo__ready = false;
}

/* Return the handle of every Opaque node in t -- its parameter and
 * return annotations, its decorators' arguments and its body -- in walk
 * order.
 */
struct opaque_census_List_int
opaque_census_collect(velo_export_arena_t *velo__out, const struct opaque_census_ast_TaskDecl *t, velo_export_err_t *velo__eout)
{
    struct opaque_census_List_int velo__o = {(int64_t *)0, 0};
    velo_export_err_clear(velo__eout);
    if (!velo__lib.velo__ready) {
        velo_export_err_set(velo__eout,
                            VELO_ERROR_INVALID_ARGUMENT, NULL, 0, 0);
        return velo__o;
    }
    if (velo__lib.velo__busy) {
        velo_export_err_set(velo__eout,
                            VELO_ERROR_INVALID_ARGUMENT, NULL, 0, 0);
        return velo__o;
    }
    if (velo__out == NULL) {
        velo_export_err_set(velo__eout,
                            VELO_ERROR_INVALID_ARGUMENT, NULL, 0, 0);
        return velo__o;
    }
    velo__lib.velo__busy = true;
    velo_arena_t *velo__arena = &velo__lib.velo__arena;
    velo_arena_mark_t velo__mark = velo_arena_mark(velo__arena);
    velo_error_code_t velo__status = VELO_SUCCESS;
    velo_error_code_t *velo__err = &velo__status;
    velo_cgsite_reset();
    velo_cgmsg_reset();
    velo_cgerr_bind(velo__err);
    velo_cgptrmap velo__iseen = {(const void **)0, (void **)0, 0, 0};
    struct ocpass_ast___M___TaskDecl *velo__a_t = opaque_census_ast_TaskDecl___I___in(velo__arena, t, &velo__iseen, velo__err);
    velo_list_i64 *velo__r = NULL;
    if (velo__status == VELO_SUCCESS) {
        velo__r = ocpass_collect(velo__arena, velo__err, velo__a_t);
    }
    velo_cgerr_bind(NULL);
    if (velo__status != VELO_SUCCESS) {
        const velo_cg_site_t *velo__s =
            velo_cg_fault_site(velo_cgsite_get());
        velo_export_err_set(velo__eout, velo__status, velo__s->path,
                            velo__s->line, velo__s->col);
    } else {
        velo_arena_mark_t velo__omark =
            velo_arena_mark(&velo__out->velo__arena);
        velo_error_code_t velo__ostatus = VELO_SUCCESS;
        velo_cgerr_bind(&velo__ostatus);
        velo__o = opaque_census_List_int___I___out(velo__out, velo__r, &velo__ostatus);
        velo_cgerr_bind(NULL);
        if (velo__ostatus != VELO_SUCCESS) {
            velo_arena_rewind(&velo__out->velo__arena, velo__omark);
            velo__o.items = NULL;
            velo__o.len = 0;
            velo_export_err_set(velo__eout,
                                VELO_ERROR_OUT_OF_MEMORY, NULL, 0, 0);
        }
    }
    velo_arena_rewind(velo__arena, velo__mark);
    velo__lib.velo__busy = false;
    return velo__o;
}

