/* SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool */
/* Generated from opaque_census.velo by the C backend (velo --emit-lib). Do not edit. */
#ifndef VELO_EXPORT_OPAQUE_CENSUS_H
#define VELO_EXPORT_OPAQUE_CENSUS_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/cgexport.h"

/* Every function below takes a trailing velo_export_err_t out-parameter.
 * On return, `code == VELO_SUCCESS` means the call ran and the returned
 * value is its result; anything else means it FAULTED, the return value
 * is that type's zero, and `path`/`line`/`col` say where (line 0 = the
 * emitter recorded no position). The pointer may be NULL, and then a
 * fault is indistinguishable from a zero result — pass one. */

#ifdef __cplusplus
extern "C" {
#endif

/* A function whose FIRST parameter is a velo_export_arena_t * takes or returns a
 * BY-REFERENCE value (a velo str/bytes crosses as velo_export_str_t, a struct as a
 * pointer to its mirror below, a List[T] as its `struct <stem>_List_<T>` mirror by
 * value). Its
 * arguments are borrowed for the call and deep-copied — free yours as soon
 * as it returns. A by-reference result is deep-copied into THAT arena, NUL-terminated,
 * valid until velo_export_arena_reset/_destroy on it (not merely until the
 * next call), and aliases neither library nor argument memory. On a fault
 * the result is the type's zero ({"", 0}; NULL for a struct; {NULL, 0} for a list; 0 for an enum) and nothing was left in your
 * arena. A NULL arena is VELO_ERROR_INVALID_ARGUMENT. The full contract:
 * velo/lang/cgexport.h, "THE OWNERSHIP CONTRACT". */

/* A velo sum crosses by value as its `struct <stem>_X` mirror below; on a fault it is
 * {<stem>_X_NONE, {NULL}}, the same zero a None value has. */

/* THE C MIRRORS of the velo types this library's exports take or return:
 * independent plain-C spellings generated from the
 * same declarations as the unit's internal structs. A struct crosses as a
 * POINTER (NULL = None): borrowed and deep-copied when passed, deep-copied into
 * your arena when returned (sharing and cycles preserved both ways). A str
 * or bytes field is a velo_export_str_t; an enum field is its mirror enum. Use
 * DESIGNATED initialisers: a field added to the velo struct is appended here.
 * An enum ordinal outside the declaration, or a malformed string field, is
 * refused with VELO_ERROR_INVALID_ARGUMENT. A List[T] is a `struct <stem>_List_<T>
 * {items, len}` BY VALUE: `len` is authoritative on input and
 * `items` may be NULL only with len 0 (else VELO_ERROR_INVALID_ARGUMENT); on output
 * `items` lives in your arena; {NULL, 0} is the empty list, and a struct element
 * that is NULL is None. LIMITS: the struct copy is recursive C — one frame per
 * level of struct NESTING (two per level nested through a list field), so a
 * chain some hundred thousand structs deep can overflow the stack; a list's
 * LENGTH adds no depth (its elements are walked iteratively) — and the identity
 * map is hashed (a crossing is O(n) in nodes). */

/* A velo SUM `type X = A | B` crosses BY VALUE as `struct <stem>_X { tag; union
 * { struct <stem>_A *A; ... } as; }`: `tag` is the variant's 1-based
 * order in the declaration (the `enum <stem>_X_tag` beside it), 0 = None. A
 * zero-initialised sum is None; a NULL payload under any tag is None, as is a NONE
 * tag over any payload; a tag the
 * enum does not have is VELO_ERROR_INVALID_ARGUMENT. The payload struct is
 * identity-mapped like any other struct, so sharing and cycles through a sum
 * cross intact; a List[X] is an array of the by-value mirror. */

/* The binary operators a `Binary` expression's `op` field may carry. */
enum opaque_census_ast_BinOp {
    opaque_census_ast_BinOp_ADD = 0,
    opaque_census_ast_BinOp_SUB = 1,
    opaque_census_ast_BinOp_MUL = 2,
    opaque_census_ast_BinOp_DIV = 3,
    opaque_census_ast_BinOp_FLOORDIV = 4,
    opaque_census_ast_BinOp_MOD = 5,
    opaque_census_ast_BinOp_POW = 6,
    opaque_census_ast_BinOp_SHL = 7,
    opaque_census_ast_BinOp_SHR = 8,
    opaque_census_ast_BinOp_BITAND = 9,
    opaque_census_ast_BinOp_BITOR = 10,
    opaque_census_ast_BinOp_BITXOR = 11,
    opaque_census_ast_BinOp_EQ = 12,
    opaque_census_ast_BinOp_NE = 13,
    opaque_census_ast_BinOp_LT = 14,
    opaque_census_ast_BinOp_LE = 15,
    opaque_census_ast_BinOp_GT = 16,
    opaque_census_ast_BinOp_GE = 17,
    opaque_census_ast_BinOp_AND = 18,
    opaque_census_ast_BinOp_OR = 19,
    opaque_census_ast_BinOp_IN = 20
};

/* The unary operators a `Unary` expression's `op` field may carry. */
enum opaque_census_ast_UnOp {
    opaque_census_ast_UnOp_NEG = 0,
    opaque_census_ast_UnOp_INVERT = 1,
    opaque_census_ast_UnOp_NOT = 2,
    opaque_census_ast_UnOp_POS = 3
};

/* How an `Assign` statement combines its target with its value: plain
 * `=`, or a compound form (`+=` `-=` `*=` `/=` `//=` `%=` `**=` `<<=` `>>=`
 * `&=` `|=` `^=`).
 */
enum opaque_census_ast_AssignOp {
    opaque_census_ast_AssignOp_SET = 0,
    opaque_census_ast_AssignOp_ADD = 1,
    opaque_census_ast_AssignOp_SUB = 2,
    opaque_census_ast_AssignOp_MUL = 3,
    opaque_census_ast_AssignOp_DIV = 4,
    opaque_census_ast_AssignOp_FLOORDIV = 5,
    opaque_census_ast_AssignOp_MOD = 6,
    opaque_census_ast_AssignOp_POW = 7,
    opaque_census_ast_AssignOp_SHL = 8,
    opaque_census_ast_AssignOp_SHR = 9,
    opaque_census_ast_AssignOp_BITAND = 10,
    opaque_census_ast_AssignOp_BITOR = 11,
    opaque_census_ast_AssignOp_BITXOR = 12
};

/* The kind of a `match` arm's `Pattern` (gitea #372). The ordinals
 * mirror the compiler's own pattern kinds one for one; the sequence,
 * mapping and refinement patterns are not curated (a `match` using one
 * anywhere reflects whole as `Opaque`).
 */
enum opaque_census_ast_PatKind {
    opaque_census_ast_PatKind_WILDCARD = 0,
    opaque_census_ast_PatKind_CAPTURE = 1,
    opaque_census_ast_PatKind_LITERAL = 2,
    opaque_census_ast_PatKind_STRUCT = 3,
    opaque_census_ast_PatKind_OR = 4
};

struct opaque_census_ast_SourcePos;
struct opaque_census_ast_Type;
struct opaque_census_ast_Ident;
struct opaque_census_ast_Int;
struct opaque_census_ast_Float;
struct opaque_census_ast_Str;
struct opaque_census_ast_Bool;
struct opaque_census_ast_NoneLit;
struct opaque_census_ast_Char;
struct opaque_census_ast_Bytes;
struct opaque_census_ast_Duration;
struct opaque_census_ast_Binary;
struct opaque_census_ast_Unary;
struct opaque_census_ast_KwArg;
struct opaque_census_ast_Call;
struct opaque_census_ast_Attr;
struct opaque_census_ast_Index;
struct opaque_census_ast_MultiIndex;
struct opaque_census_ast_Propagate;
struct opaque_census_ast_ListLit;
struct opaque_census_ast_TupleLit;
struct opaque_census_ast_SetLit;
struct opaque_census_ast_DictLit;
struct opaque_census_ast_Cond;
struct opaque_census_ast_Slice;
struct opaque_census_ast_Opaque;
struct opaque_census_ast_Let;
struct opaque_census_ast_Assign;
struct opaque_census_ast_ExprStmt;
struct opaque_census_ast_Return;
struct opaque_census_ast_Fail;
struct opaque_census_ast_If;
struct opaque_census_ast_While;
struct opaque_census_ast_For;
struct opaque_census_ast_Block;
struct opaque_census_ast_Pass;
struct opaque_census_ast_Break;
struct opaque_census_ast_Continue;
struct opaque_census_ast_Sleep;
struct opaque_census_ast_Defer;
struct opaque_census_ast_With;
struct opaque_census_ast_Pattern;
struct opaque_census_ast_MatchArm;
struct opaque_census_ast_Match;
struct opaque_census_ast_Param;
struct opaque_census_ast_Meta;
struct opaque_census_ast_TaskDecl;

/* The tag of a velo sum value: its variant's 1-based declaration order; 0 is None. */
enum opaque_census_ast_Expr_tag {
    opaque_census_ast_Expr_NONE = 0, /* a None value: as.* is NULL */
    opaque_census_ast_Expr_Ident = 1,
    opaque_census_ast_Expr_Int = 2,
    opaque_census_ast_Expr_Float = 3,
    opaque_census_ast_Expr_Str = 4,
    opaque_census_ast_Expr_Bool = 5,
    opaque_census_ast_Expr_NoneLit = 6,
    opaque_census_ast_Expr_Char = 7,
    opaque_census_ast_Expr_Bytes = 8,
    opaque_census_ast_Expr_Duration = 9,
    opaque_census_ast_Expr_Binary = 10,
    opaque_census_ast_Expr_Unary = 11,
    opaque_census_ast_Expr_Call = 12,
    opaque_census_ast_Expr_Attr = 13,
    opaque_census_ast_Expr_Index = 14,
    opaque_census_ast_Expr_MultiIndex = 15,
    opaque_census_ast_Expr_Propagate = 16,
    opaque_census_ast_Expr_ListLit = 17,
    opaque_census_ast_Expr_TupleLit = 18,
    opaque_census_ast_Expr_SetLit = 19,
    opaque_census_ast_Expr_DictLit = 20,
    opaque_census_ast_Expr_Cond = 21,
    opaque_census_ast_Expr_Slice = 22,
    opaque_census_ast_Expr_Opaque = 23
};
/* `tag` says which `as.*` member holds the value; a NULL payload is None whatever
 * the tag says, a NONE tag is None whatever `as.*` holds, and a tag outside the
 * enum is VELO_ERROR_INVALID_ARGUMENT. */
struct opaque_census_ast_Expr {
    enum opaque_census_ast_Expr_tag tag;
    union {
        struct opaque_census_ast_Ident *Ident;
        struct opaque_census_ast_Int *Int;
        struct opaque_census_ast_Float *Float;
        struct opaque_census_ast_Str *Str;
        struct opaque_census_ast_Bool *Bool;
        struct opaque_census_ast_NoneLit *NoneLit;
        struct opaque_census_ast_Char *Char;
        struct opaque_census_ast_Bytes *Bytes;
        struct opaque_census_ast_Duration *Duration;
        struct opaque_census_ast_Binary *Binary;
        struct opaque_census_ast_Unary *Unary;
        struct opaque_census_ast_Call *Call;
        struct opaque_census_ast_Attr *Attr;
        struct opaque_census_ast_Index *Index;
        struct opaque_census_ast_MultiIndex *MultiIndex;
        struct opaque_census_ast_Propagate *Propagate;
        struct opaque_census_ast_ListLit *ListLit;
        struct opaque_census_ast_TupleLit *TupleLit;
        struct opaque_census_ast_SetLit *SetLit;
        struct opaque_census_ast_DictLit *DictLit;
        struct opaque_census_ast_Cond *Cond;
        struct opaque_census_ast_Slice *Slice;
        struct opaque_census_ast_Opaque *Opaque;
    } as;
};

/* The tag of a velo sum value: its variant's 1-based declaration order; 0 is None. */
enum opaque_census_ast_Stmt_tag {
    opaque_census_ast_Stmt_NONE = 0, /* a None value: as.* is NULL */
    opaque_census_ast_Stmt_Let = 1,
    opaque_census_ast_Stmt_Assign = 2,
    opaque_census_ast_Stmt_ExprStmt = 3,
    opaque_census_ast_Stmt_Return = 4,
    opaque_census_ast_Stmt_Fail = 5,
    opaque_census_ast_Stmt_If = 6,
    opaque_census_ast_Stmt_While = 7,
    opaque_census_ast_Stmt_For = 8,
    opaque_census_ast_Stmt_Block = 9,
    opaque_census_ast_Stmt_Pass = 10,
    opaque_census_ast_Stmt_Break = 11,
    opaque_census_ast_Stmt_Continue = 12,
    opaque_census_ast_Stmt_Sleep = 13,
    opaque_census_ast_Stmt_Defer = 14,
    opaque_census_ast_Stmt_With = 15,
    opaque_census_ast_Stmt_Match = 16,
    opaque_census_ast_Stmt_Opaque = 17
};
/* `tag` says which `as.*` member holds the value; a NULL payload is None whatever
 * the tag says, a NONE tag is None whatever `as.*` holds, and a tag outside the
 * enum is VELO_ERROR_INVALID_ARGUMENT. */
struct opaque_census_ast_Stmt {
    enum opaque_census_ast_Stmt_tag tag;
    union {
        struct opaque_census_ast_Let *Let;
        struct opaque_census_ast_Assign *Assign;
        struct opaque_census_ast_ExprStmt *ExprStmt;
        struct opaque_census_ast_Return *Return;
        struct opaque_census_ast_Fail *Fail;
        struct opaque_census_ast_If *If;
        struct opaque_census_ast_While *While;
        struct opaque_census_ast_For *For;
        struct opaque_census_ast_Block *Block;
        struct opaque_census_ast_Pass *Pass;
        struct opaque_census_ast_Break *Break;
        struct opaque_census_ast_Continue *Continue;
        struct opaque_census_ast_Sleep *Sleep;
        struct opaque_census_ast_Defer *Defer;
        struct opaque_census_ast_With *With;
        struct opaque_census_ast_Match *Match;
        struct opaque_census_ast_Opaque *Opaque;
    } as;
};

/* A velo List[ast_Param]: `len` elements at `items`; {NULL, 0} is empty. */
struct opaque_census_List_ast_Param {
    struct opaque_census_ast_Param **items; /* an element that is NULL is None */
    int64_t len;
};

/* A velo List[ast_Type]: `len` elements at `items`; {NULL, 0} is empty. */
struct opaque_census_List_ast_Type {
    struct opaque_census_ast_Type **items; /* an element that is NULL is None */
    int64_t len;
};

/* A velo List[ast_Expr]: `len` elements at `items`; {NULL, 0} is empty. */
struct opaque_census_List_ast_Expr {
    struct opaque_census_ast_Expr *items;
    int64_t len;
};

/* A velo List[ast_SourcePos]: `len` elements at `items`; {NULL, 0} is empty. */
struct opaque_census_List_ast_SourcePos {
    struct opaque_census_ast_SourcePos **items; /* an element that is NULL is None */
    int64_t len;
};

/* A velo List[ast_KwArg]: `len` elements at `items`; {NULL, 0} is empty. */
struct opaque_census_List_ast_KwArg {
    struct opaque_census_ast_KwArg **items; /* an element that is NULL is None */
    int64_t len;
};

/* A velo List[ast_Stmt]: `len` elements at `items`; {NULL, 0} is empty. */
struct opaque_census_List_ast_Stmt {
    struct opaque_census_ast_Stmt *items;
    int64_t len;
};

/* A velo List[ast_MatchArm]: `len` elements at `items`; {NULL, 0} is empty. */
struct opaque_census_List_ast_MatchArm {
    struct opaque_census_ast_MatchArm **items; /* an element that is NULL is None */
    int64_t len;
};

/* A velo List[ast_Pattern]: `len` elements at `items`; {NULL, 0} is empty. */
struct opaque_census_List_ast_Pattern {
    struct opaque_census_ast_Pattern **items; /* an element that is NULL is None */
    int64_t len;
};

/* A velo List[ast_Meta]: `len` elements at `items`; {NULL, 0} is empty. */
struct opaque_census_List_ast_Meta {
    struct opaque_census_ast_Meta **items; /* an element that is NULL is None */
    int64_t len;
};

/* A velo List[str]: `len` elements at `items`; {NULL, 0} is empty. */
struct opaque_census_List_str {
    velo_export_str_t *items;
    int64_t len;
};

/* A velo List[int]: `len` elements at `items`; {NULL, 0} is empty. */
struct opaque_census_List_int {
    int64_t *items;
    int64_t len;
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
struct opaque_census_ast_SourcePos {
    velo_export_str_t path;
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
struct opaque_census_ast_Type {
    velo_export_str_t name;
    struct opaque_census_List_ast_Type args;
    struct opaque_census_List_ast_Expr extents;
    struct opaque_census_List_ast_Type errors;
    struct opaque_census_List_ast_Type qualifier;
    int64_t is_func; /* a velo bool: 0 or 1 */
    struct opaque_census_List_ast_Type func_ret;
    int64_t is_shared; /* a velo bool: 0 or 1 */
    int64_t nullable; /* a velo bool: 0 or 1 */
};

/* A bare name reference, e.g. `x`. `builtin` is True for a name the
 * front end PINNED to the builtin of that name (gitea #442/#445): a user
 * binding of the same name in scope does not capture it. Reflect sets it
 * from the pin, reify re-pins when it is True and refuses a True on a name
 * that is not a builtin; a macro-built `Ident("x")`
 * is unpinned. It follows `pos`, so a positional pattern is
 * `Ident(name, pos, builtin)`.
 */
struct opaque_census_ast_Ident {
    velo_export_str_t name;
    struct opaque_census_List_ast_SourcePos pos;
    int64_t builtin; /* a velo bool: 0 or 1 */
};

/* An integer literal, held as its RAW source digits (so a hex/octal/
 * binary prefix or a value wider than fits an int64 round-trips exactly;
 * digit-group underscores are NOT part of the language, `1_000` is a parse
 * error) -- nothing here parses it to an int64. One leading `-` is
 * accepted in a macro-built text (`Int(str(0 - 3))`).
 */
struct opaque_census_ast_Int {
    velo_export_str_t text;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A float literal, held as its RAW source digits. One leading `-` is
 * accepted in a macro-built text (`Float("-2.5")`), as for `Int`.
 */
struct opaque_census_ast_Float {
    velo_export_str_t text;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A string literal, held as its RAW source text INCLUDING the
 * surrounding quotes -- mirrors `velo_ast_node_t`'s own borrowed `text`
 * slice for a STRING node, so reflect/reify need no escape/unescape pass.
 */
struct opaque_census_ast_Str {
    velo_export_str_t text;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A `True`/`False` literal. */
struct opaque_census_ast_Bool {
    int64_t value; /* a velo bool: 0 or 1 */
    struct opaque_census_List_ast_SourcePos pos;
};

/* The `None` literal. Carries no fields. */
struct opaque_census_ast_NoneLit {
    struct opaque_census_List_ast_SourcePos pos;
};

/* A character literal `'…'`, held as its RAW source text INCLUDING the
 * surrounding quotes (one code point) -- mirrors `Str.text`'s own "no
 * escape/unescape pass" convention (gitea #323 S3).
 */
struct opaque_census_ast_Char {
    velo_export_str_t text;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A bytes literal `b"…"` (gitea #356), held as its RAW source text
 * INCLUDING the `b` prefix and quotes (gitea #323 S3) -- mirrors
 * `Str.text`'s own convention; both backends re-decode the body with
 * `velo_lang_bytes_unescape`, so this module carries it losslessly
 * rather than pre-decoding it itself.
 */
struct opaque_census_ast_Bytes {
    velo_export_str_t text;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A duration literal, e.g. `50ms` (gitea #323 S3), held as its RAW
 * source text -- mirrors `Int.text`'s own "no parsing here" convention.
 * Found live curating `Sleep` below: before this struct existed,
 * `sleep 50ms`'s own duration reflected as `Opaque` (a NEW gap the
 * census would otherwise have reported, since `Sleep` used to swallow
 * its whole statement, duration included, into one Opaque clone).
 */
struct opaque_census_ast_Duration {
    velo_export_str_t text;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A binary operator expression: `lhs op rhs`. */
struct opaque_census_ast_Binary {
    enum opaque_census_ast_BinOp op;
    struct opaque_census_ast_Expr lhs;
    struct opaque_census_ast_Expr rhs;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A unary operator expression: `op operand`. */
struct opaque_census_ast_Unary {
    enum opaque_census_ast_UnOp op;
    struct opaque_census_ast_Expr operand;
    struct opaque_census_List_ast_SourcePos pos;
};

/* One `name=value` keyword argument (gitea #184), e.g. inside a
 * `Call`'s `kwargs` below or a decorator `Meta`'s own `kwargs`.
 */
struct opaque_census_ast_KwArg {
    velo_export_str_t name;
    struct opaque_census_ast_Expr value;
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
struct opaque_census_ast_Call {
    struct opaque_census_ast_Expr callee;
    struct opaque_census_List_ast_Expr args;
    struct opaque_census_List_ast_KwArg kwargs;
    struct opaque_census_List_ast_SourcePos pos;
};

/* An attribute access: `base.name`. */
struct opaque_census_ast_Attr {
    struct opaque_census_ast_Expr base;
    velo_export_str_t name;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A single-argument subscript: `base[index]`. A multi-argument bracket
 * (`t[i, j]`, or an explicit generic instantiation like `f[8,4]`) is a
 * `MultiIndex`, not this struct -- see below.
 */
struct opaque_census_ast_Index {
    struct opaque_census_ast_Expr base;
    struct opaque_census_ast_Expr index;
    struct opaque_census_List_ast_SourcePos pos;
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
struct opaque_census_ast_MultiIndex {
    struct opaque_census_ast_Expr base;
    struct opaque_census_List_ast_Expr indices;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A postfix try-propagate expression: `value!`. Checked and lowered by
 * both backends exactly as a hand-written `!` is -- a `Propagate` at
 * anything but a `Let`/assign/return ROOT declines native lowering
 * (`native_tryprop_root_ok`), and the enclosing task's error set must
 * include the propagated error, same as the source form.
 */
struct opaque_census_ast_Propagate {
    struct opaque_census_ast_Expr value;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A list literal: `[elements...]`. */
struct opaque_census_ast_ListLit {
    struct opaque_census_List_ast_Expr elements;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A tuple literal: `(elements...)`. */
struct opaque_census_ast_TupleLit {
    struct opaque_census_List_ast_Expr elements;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A set literal: `{elements...}` (gitea #323 S3) -- `set()` is the
 * empty set (an empty `{}` is an empty DICT instead, so there is no
 * ambiguity -- see `DictLit`'s own doc and `velo_ast_node_t`'s
 * VELO_AST_SET/VELO_AST_DICT doc).
 */
struct opaque_census_ast_SetLit {
    struct opaque_census_List_ast_Expr elements;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A dict literal: `{k0: v0, k1: v1, ...}` (gitea #323 S3) -- `keys`/
 * `values` are PARALLEL lists, same length, in source order (the
 * parser's own alternating `items`, split into two for the same reason
 * `Call.args`/`Call.kwargs` are split rather than left interleaved). An
 * empty `{}` is an empty dict (both lists empty); an empty SET is
 * written `set()` instead, so a `DictLit` with no keys is never
 * ambiguous with an empty `SetLit`.
 */
struct opaque_census_ast_DictLit {
    struct opaque_census_List_ast_Expr keys;
    struct opaque_census_List_ast_Expr values;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A conditional (ternary) EXPRESSION (gitea #177, gitea #323 S3):
 * `then_expr if cond else else_expr` -- the expression-shaped twin of
 * `If`'s cond/then/else triple, read as a VALUE instead of run as a
 * statement. A chained `a if c1 else b if c2 else d` reflects with
 * `else_expr` itself a `Cond` (right-associative), exactly as the
 * source parses -- unlike `If`'s `elif`, there is no normalization to
 * document here.
 */
struct opaque_census_ast_Cond {
    struct opaque_census_ast_Expr cond;
    struct opaque_census_ast_Expr then_expr;
    struct opaque_census_ast_Expr else_expr;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A slice expression: `base[start:stop:step]` (gitea #323 S3) -- any
 * of `start`/`stop`/`step` may be omitted (`has_start`/`has_stop`/
 * `has_step` tell an omitted bound apart from an explicit, literal
 * `0`).
 */
struct opaque_census_ast_Slice {
    struct opaque_census_ast_Expr base;
    int64_t has_start; /* a velo bool: 0 or 1 */
    struct opaque_census_ast_Expr start;
    int64_t has_stop; /* a velo bool: 0 or 1 */
    struct opaque_census_ast_Expr stop;
    int64_t has_step; /* a velo bool: 0 or 1 */
    struct opaque_census_ast_Expr step;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A node outside the curated `ast` surface -- an internal
 * `velo_ast_node_t` kind this module does not name, or one `ast.h` grows
 * later. A macro may carry and splice an `Opaque` value but not inspect
 * it: `handle` is a marshaller-private key, meaningful only to the C call
 * that produced it, and carries no meaning across two separate reflect
 * calls. Shared by both `Expr` and `Stmt` (a struct may be a member of more
 * than one sum type).
 */
struct opaque_census_ast_Opaque {
    int64_t handle;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A local declaration: `[mut] name[: type_ann] [= init]`. */
struct opaque_census_ast_Let {
    velo_export_str_t name;
    int64_t mutable; /* a velo bool: 0 or 1 */
    int64_t has_type; /* a velo bool: 0 or 1 */
    struct opaque_census_ast_Type *type_ann; /* NULL = None */
    int64_t has_init; /* a velo bool: 0 or 1 */
    struct opaque_census_ast_Expr init;
    struct opaque_census_List_ast_SourcePos pos;
};

/* An assignment statement: `target op value` (`op` distinguishes plain
 * `=` from the compound forms).
 */
struct opaque_census_ast_Assign {
    struct opaque_census_ast_Expr target;
    enum opaque_census_ast_AssignOp op;
    struct opaque_census_ast_Expr value;
    struct opaque_census_List_ast_SourcePos pos;
};

/* An expression evaluated for its effect, its value discarded. */
struct opaque_census_ast_ExprStmt {
    struct opaque_census_ast_Expr value;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A `return`, with or without a value. */
struct opaque_census_ast_Return {
    int64_t has_value; /* a velo bool: 0 or 1 */
    struct opaque_census_ast_Expr value;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A `fail value` statement -- raises the enclosing task's declared
 * error type. Checked by the ordinary `fail` arm against the enclosing
 * task's `! E` set at the splice site, and lowered by both backends'
 * existing `fail` arms; a macro-emitted `Fail` needs no arm of its own in
 * either the checker or a backend.
 */
struct opaque_census_ast_Fail {
    struct opaque_census_ast_Expr value;
    struct opaque_census_List_ast_SourcePos pos;
};

/* An `if`/`elif`/`else` chain. `else_body` is empty for no `else`; an
 * `elif` reflects into a ONE-ELEMENT `else_body` whose sole statement is
 * another `If` -- exactly how an explicit `else:` containing a single `if`
 * parses, which is what `elif` already desugars to in the grammar, so this
 * loses no distinction the source itself preserves.
 */
struct opaque_census_ast_If {
    struct opaque_census_ast_Expr cond;
    struct opaque_census_List_ast_Stmt then_body;
    struct opaque_census_List_ast_Stmt else_body;
    struct opaque_census_List_ast_SourcePos pos;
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
struct opaque_census_ast_While {
    struct opaque_census_ast_Expr cond;
    struct opaque_census_List_ast_Stmt body;
    int64_t has_label; /* a velo bool: 0 or 1 */
    velo_export_str_t label;
    int64_t is_coop; /* a velo bool: 0 or 1 */
    struct opaque_census_List_ast_SourcePos pos;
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
struct opaque_census_ast_For {
    velo_export_str_t var_name;
    int64_t has_type; /* a velo bool: 0 or 1 */
    struct opaque_census_ast_Type *var_type; /* NULL = None */
    struct opaque_census_ast_Expr iterable;
    struct opaque_census_List_ast_Stmt body;
    int64_t has_label; /* a velo bool: 0 or 1 */
    velo_export_str_t label;
    int64_t is_coop; /* a velo bool: 0 or 1 */
    struct opaque_census_List_ast_SourcePos pos;
};

/* A statement block. */
struct opaque_census_ast_Block {
    struct opaque_census_List_ast_Stmt body;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A statement that does nothing, on purpose. Carries no fields. */
struct opaque_census_ast_Pass {
    struct opaque_census_List_ast_SourcePos pos;
};

/* A `break` statement (gitea #323 S3), optionally naming the loop to
 * exit (`break name`, gitea #63) -- `has_label` tells an explicit label
 * apart from an unlabeled `break` exiting the innermost enclosing loop.
 */
struct opaque_census_ast_Break {
    int64_t has_label; /* a velo bool: 0 or 1 */
    velo_export_str_t label;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A `continue` statement (gitea #323 S3), optionally naming the loop
 * to continue (`continue name`, gitea #63) -- mirrors `Break`'s own
 * `has_label`/`label` exactly.
 */
struct opaque_census_ast_Continue {
    int64_t has_label; /* a velo bool: 0 or 1 */
    velo_export_str_t label;
    struct opaque_census_List_ast_SourcePos pos;
};

/* The timer park a statement `time.sleep(<duration>)` is (gitea #323
 * S3). It does not keep the qualifier written, so its source is
 * `time.sleep(...)`, which re-parses where `import time` is in scope.
 */
struct opaque_census_ast_Sleep {
    struct opaque_census_ast_Expr duration;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A `defer:` / `errdefer:` block (gitea #323 S3) -- `on_error_only`
 * tells the two apart (an `errdefer` body runs only on an
 * error-propagation exit).
 */
struct opaque_census_ast_Defer {
    struct opaque_census_List_ast_Stmt body;
    int64_t on_error_only; /* a velo bool: 0 or 1 */
    struct opaque_census_List_ast_SourcePos pos;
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
struct opaque_census_ast_With {
    velo_export_str_t name;
    int64_t has_deadline; /* a velo bool: 0 or 1 */
    struct opaque_census_ast_Expr deadline;
    int64_t has_isolate; /* a velo bool: 0 or 1 */
    struct opaque_census_ast_Expr isolate;
    struct opaque_census_List_ast_Stmt body;
    struct opaque_census_List_ast_SourcePos pos;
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
struct opaque_census_ast_Pattern {
    enum opaque_census_ast_PatKind kind;
    velo_export_str_t name;
    struct opaque_census_List_ast_Expr literal;
    struct opaque_census_List_ast_Pattern subpatterns;
    struct opaque_census_List_ast_SourcePos pos;
};

/* One `case pattern [if guard]:` arm of a `Match` (gitea #372).
 * `has_guard` tells an unguarded arm apart from one whose guard is
 * present; `pos` as on `Pattern`.
 */
struct opaque_census_ast_MatchArm {
    struct opaque_census_ast_Pattern *pattern; /* NULL = None */
    int64_t has_guard; /* a velo bool: 0 or 1 */
    struct opaque_census_ast_Expr guard;
    struct opaque_census_List_ast_Stmt body;
    struct opaque_census_List_ast_SourcePos pos;
};

/* A `match subject:` statement (gitea #372): `arms` are tried in
 * order and the first matching one runs. A `match` with any uncurated
 * pattern kind (see `PatKind`) reflects whole as `Opaque`.
 */
struct opaque_census_ast_Match {
    struct opaque_census_ast_Expr subject;
    struct opaque_census_List_ast_MatchArm arms;
    struct opaque_census_List_ast_SourcePos pos;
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
struct opaque_census_ast_Param {
    velo_export_str_t name;
    struct opaque_census_ast_Type *type_ann; /* NULL = None */
    int64_t mutable; /* a velo bool: 0 or 1 */
    int64_t keyword_only; /* a velo bool: 0 or 1 */
    int64_t has_default; /* a velo bool: 0 or 1 */
    int64_t is_vararg; /* a velo bool: 0 or 1 */
    int64_t has_type; /* a velo bool: 0 or 1 */
    int64_t positional_only; /* a velo bool: 0 or 1 */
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
struct opaque_census_ast_Meta {
    velo_export_str_t name;
    struct opaque_census_List_ast_Expr args;
    struct opaque_census_List_ast_KwArg kwargs;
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
struct opaque_census_ast_TaskDecl {
    velo_export_str_t name;
    struct opaque_census_List_ast_Param params;
    int64_t has_ret; /* a velo bool: 0 or 1 */
    struct opaque_census_ast_Type *ret_type; /* NULL = None */
    struct opaque_census_List_ast_Stmt body;
    velo_export_str_t doc;
    int64_t is_async; /* a velo bool: 0 or 1 */
    int64_t has_body; /* a velo bool: 0 or 1 */
    int64_t is_generator; /* a velo bool: 0 or 1 */
    struct opaque_census_List_ast_Meta metas;
    struct opaque_census_List_str type_params;
};

/* THE SHAPE TABLES: each mirror's layout as field kinds and
 * offsets (velo_export_shape_t / velo_export_sum_t, cgexport.h), generated from the
 * same declaration as the mirror and pinned with offsetof/sizeof on it. Read by
 * velo/lang/exportvalue.h's generic converter; a host calling the functions
 * below needs none of them. */
extern const velo_export_shape_t opaque_census_shape_ast_SourcePos;
extern const velo_export_shape_t opaque_census_shape_ast_Type;
extern const velo_export_shape_t opaque_census_shape_ast_Ident;
extern const velo_export_shape_t opaque_census_shape_ast_Int;
extern const velo_export_shape_t opaque_census_shape_ast_Float;
extern const velo_export_shape_t opaque_census_shape_ast_Str;
extern const velo_export_shape_t opaque_census_shape_ast_Bool;
extern const velo_export_shape_t opaque_census_shape_ast_NoneLit;
extern const velo_export_shape_t opaque_census_shape_ast_Char;
extern const velo_export_shape_t opaque_census_shape_ast_Bytes;
extern const velo_export_shape_t opaque_census_shape_ast_Duration;
extern const velo_export_shape_t opaque_census_shape_ast_Binary;
extern const velo_export_shape_t opaque_census_shape_ast_Unary;
extern const velo_export_shape_t opaque_census_shape_ast_KwArg;
extern const velo_export_shape_t opaque_census_shape_ast_Call;
extern const velo_export_shape_t opaque_census_shape_ast_Attr;
extern const velo_export_shape_t opaque_census_shape_ast_Index;
extern const velo_export_shape_t opaque_census_shape_ast_MultiIndex;
extern const velo_export_shape_t opaque_census_shape_ast_Propagate;
extern const velo_export_shape_t opaque_census_shape_ast_ListLit;
extern const velo_export_shape_t opaque_census_shape_ast_TupleLit;
extern const velo_export_shape_t opaque_census_shape_ast_SetLit;
extern const velo_export_shape_t opaque_census_shape_ast_DictLit;
extern const velo_export_shape_t opaque_census_shape_ast_Cond;
extern const velo_export_shape_t opaque_census_shape_ast_Slice;
extern const velo_export_shape_t opaque_census_shape_ast_Opaque;
extern const velo_export_sum_t opaque_census_sum_ast_Expr;
extern const velo_export_shape_t opaque_census_shape_ast_Let;
extern const velo_export_shape_t opaque_census_shape_ast_Assign;
extern const velo_export_shape_t opaque_census_shape_ast_ExprStmt;
extern const velo_export_shape_t opaque_census_shape_ast_Return;
extern const velo_export_shape_t opaque_census_shape_ast_Fail;
extern const velo_export_shape_t opaque_census_shape_ast_If;
extern const velo_export_shape_t opaque_census_shape_ast_While;
extern const velo_export_shape_t opaque_census_shape_ast_For;
extern const velo_export_shape_t opaque_census_shape_ast_Block;
extern const velo_export_shape_t opaque_census_shape_ast_Pass;
extern const velo_export_shape_t opaque_census_shape_ast_Break;
extern const velo_export_shape_t opaque_census_shape_ast_Continue;
extern const velo_export_shape_t opaque_census_shape_ast_Sleep;
extern const velo_export_shape_t opaque_census_shape_ast_Defer;
extern const velo_export_shape_t opaque_census_shape_ast_With;
extern const velo_export_shape_t opaque_census_shape_ast_Pattern;
extern const velo_export_shape_t opaque_census_shape_ast_MatchArm;
extern const velo_export_shape_t opaque_census_shape_ast_Match;
extern const velo_export_sum_t opaque_census_sum_ast_Stmt;
extern const velo_export_shape_t opaque_census_shape_ast_Param;
extern const velo_export_shape_t opaque_census_shape_ast_Meta;
extern const velo_export_shape_t opaque_census_shape_ast_TaskDecl;

/* Bring the library up: create the arena and pools the
 * generated code allocates from. Idempotent, and it must be called
 * before any function below — one that is not returns a zero value
 * with VELO_ERROR_INVALID_ARGUMENT on its error out-parameter.
 *
 * NOT THREAD-SAFE: there is one library context, so one host thread
 * calls these at a time, and a RE-ENTRANT call (one made while another
 * exported function of this library is still running, e.g. from a C
 * callback the body reached) is refused with the same error rather
 * than left undefined — and opaque_census_fini called from such a callback
 * returns without tearing anything down. It does NOT create or touch a velo engine,
 * so it is safe to call from a host that already runs one. */
bool opaque_census_init(void);

/* Release everything opaque_census_init created. Idempotent; calling an
 * exported function after it is the not-initialised error again. */
void opaque_census_fini(void);

/* Return the handle of every Opaque node in t -- its parameter and
 * return annotations, its decorators' arguments and its body -- in walk
 * order.
 */
struct opaque_census_List_int opaque_census_collect(velo_export_arena_t *velo__out, const struct opaque_census_ast_TaskDecl *t, velo_export_err_t *velo__eout);

#ifdef __cplusplus
}
#endif

#endif /* VELO_EXPORT_OPAQUE_CENSUS_H */
