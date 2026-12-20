/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file ast.h
 * @brief domain.velo abstract syntax tree.
 *
 * A single node type with a kind tag and a small set of generic slots
 * (@c a / @c b / @c c children, an @c items list, a borrowed @c text slice, an
 * operator, a flag). Each kind documents which slots it uses — a compact
 * representation that keeps the parser and the (eventual) task-lowering pass
 * small. Text slices borrow the token list's source copy, so the
 * @ref velo_token_list_t that produced the AST must outlive it. See
 * docs/lang/README.md.
 */
#ifndef VELO_LANG_AST_H
#define VELO_LANG_AST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/lang/ast_call_kind.h" /* velo_ast_call_kind_t */
#include "velo/lang/fuse.h" /* VELO_FUSE_MAX_LEAVES (the alias below) — a
                               <stdint.h>-only leaf, no heavier than this
                               header's own includes */
#include "velo/lang/token.h"

/* Completed by lexer.h; the PROGRAM node owns f-string desugar sub-token-lists
 * (see velo_ast_node::aux_tokens). */
struct velo_token_list;

/** AST node kinds. The slot legend in each comment is (a, b, c, items, text,
 *  op, flag); unused slots are NULL/0. */
typedef enum velo_ast_kind {
    VELO_AST_PROGRAM,       /**< items = top-level declarations; ival = 1 once
                               the native park hoist rewrote it. */
    VELO_AST_TASK_DECL,     /**< text=name, items=params, a=return type or NULL,
                               b=body block, flag=async; c = generic parameters
                               (a container of IDENTs — an IDENT carrying an
                               annotation in its own `a` is a CONST-GENERIC
                               VALUE parameter, `N: int`). */
    VELO_AST_STRUCT_DECL,   /**< text=name, items=fields; b=methods container;
                               a = a VELO_AST_INVARIANT clause or NULL; c = type
                               params; flag = an `@extern` HANDLE: body-less (an
                               opaque handle, no field list — distinct from an
                               empty body) as parsed, and the type checker's
                               entry ALSO sets it on a bodied starred-name
                               `@extern` struct (a handle VIEW — items are
                               read-only field views through the pointer). */
    VELO_AST_PROTOCOL_DECL, /**< text=name; b=method-signature container (each a
                               bodyless TASK_DECL). A struct satisfies it
                               structurally (has matching methods). */
    VELO_AST_ENUM_DECL,     /**< text=name; items=member IDENT nodes, each with
                               its int value baked into @c ival (64-bit;
                               auto-numbered from 0, or an explicit `= N`).
                               Erases to int. b=methods container (mirrors
                               STRUCT_DECL's) — a method's receiver
                               `self` is typed to the enum itself (an int64 ordinal,
                               BY VALUE: `mut self` is a checker error, since
                               an enum has no fields to mutate). No type
                               params, no monomorphization: an enum is never
                               generic, so a method resolves and lowers
                               exactly once. */
    VELO_AST_SUM_DECL,      /**< `type X = A | B | …`: text=name; items=variant
                               IDENT nodes (each names an existing struct). A
                               nominal tagged union — a value is one of the
                               variant structs, dispatched by `match`. */
    VELO_AST_REFINE_DECL,   /**< `type X = B where <pred>`: text=name,
                                   a=the BASE type node, b=the predicate
                               expression   over `self`. A nominal newtype ERASED
                               at   runtime   — it keeps its base's representation
                               and   its base's   type KIND, carrying only a
                               `refine`   back-pointer   in the checker, so no
                               backend needs to   know the   form exists. Told
                               apart   from a SUM_DECL by   the   `where`, which
                               is   CONTEXT-SENSITIVE: `where` is   a   live
                               identifier   elsewhere and is not reserved. */
    VELO_AST_CONST_DECL,    /**< `const NAME: T = <literal>`: text=name, a=type
                                     annotation, b=the literal. A module-level
                               named    constant, and ONLY module-level — a local
                               binding    is already immutable unless declared
                               `mut`,    so    the gap this fills is a module
                               having    no way to    export a value (which is why
                               `pi` was a    builtin).    FOLDED AWAY by the type
                               check: a    reference    to it    is rewritten into
                               @c    b's literal,    so NO    BACKEND    EVER SEES
                               A    REFERENCE — only the    decl, which    every
                               top-level    walk must skip. */
    VELO_AST_IMPORT, /**< text=module path (`math`, `gpu.cuda`: the loader
                        points it at the module's ONE canonical spelling);
                        import_from=its mod_id (set by the loader). `from X
                        import a,b`: items=named IDENT nodes, flag=false. A
                        `from X import y as z` item's text=the real name y
                        (which decl), a=the alias IDENT z (the LOCAL name);
                        velo_ast_reachable_as owns that split. `from X import
                        *`: items empty, flag=false (wildcard — all
                        flat-visible). `import X` (dotted): items empty,
                        FLAG=TRUE — binds NO flat name, reached only as
                        `X.member`. The flag is what tells the two empty-items
                        forms apart (velo_ast_visible_from reads it). `import X
                        as Y`: a=the alias IDENT (Y), the source qualifier; text
                        stays the real module name X (velo_ast_import_qualifier
                        owns the choice). */
    VELO_AST_META,   /**< A compile-time meta attribute (see
                            velo/lang/meta.h): text=name, items=arguments
                            (positional, then VELO_AST_KWARG `key=value`
                            nodes). Never executed. @c flag splits the two
                            forms: a DECORATOR (`@name` / `@name[args]`,
                            flag=false) parameterises what follows and is
                            held in that node's @c metas list; an ACTION
                            (`@name(args)`, flag=true) decorates nothing,
                            fires where it is written, and is held in the
                            PROGRAM's @c actions list. */
    VELO_AST_PARAM,  /**< text=name, a=type or NULL, flag=`mut`,
                         b=default value expr or NULL (optional param),
                         aux=velo_ast_param_kind_t (normal, star-args or kwargs),
                         op=VELO_TOK_STAR if keyword-only (after a bare `*`).
                         For star-args and kwargs, @c a annotates the element /
                         value type. */
    VELO_AST_FIELD,  /**< text=name, a=type, b=default value expr or
                         NULL (optional field). */
    VELO_AST_TYPE,   /**< text=name, items=type args (e.g. list[float]),
                         flag=a qualifier: `shared` (`shared Dict[K, V]`), or
                         `served` when ival is VELO_AST_TYPE_SERVED. */
    VELO_AST_BLOCK,  /**< items = statements. */

    VELO_AST_LET,    /**< text=name, a=type or NULL, b=init or NULL, flag=`mut`
                        (immutable by default: an immutable binding's value cannot
                        be mutated in place). */
    VELO_AST_ASSIGN, /**< a=target expr, b=value expr, op = =/+=/-=. */
    VELO_AST_RETURN, /**< a=value expr or NULL. */
    VELO_AST_YIELD,  /**< a=value expr. Only inside a generator task's body
                        (`-> yields T`, is_generator); `yield from e` is
                        parse-desugared to `for <it> in e: yield <it>`, so
                        this is the ONE yield form downstream. */
    VELO_AST_FOR,    /**< text=loop var, a=var type or NULL, b=iterable, c=body.
                        label/label_len = optional `as name` loop label, NULL when
                        unlabeled. */
    VELO_AST_IF, /**< a=cond, b=then block, c=else branch (another VELO_AST_IF
                    for `elif`, a VELO_AST_BLOCK for `else`, or NULL). */
    VELO_AST_WHILE, /**< a=cond, b=body block. label/label_len = optional
                       `as name` loop label, NULL when
                       unlabeled. */
    VELO_AST_MATCH, /**< a=subject expr, items=arms (VELO_AST_MATCH_CASE), tried
                       in order; the first matching arm runs, else fall through.
                       flag=set by the type checker (enum_match_is_total,
                       typecheck_expr.c): true when the subject is a
                       non-`@flags` enum and the arms' plain member patterns
                       cover every member, or an unguarded arm is an
                       irrefutable tuple sequence pattern — an
                       alternate way match_terminates admits totality,
                       beside an unguarded wildcard/capture arm. */
    VELO_AST_MATCH_CASE, /**< a=pattern (VELO_AST_PATTERN), b=guard expr or
                            NULL, c=body block (`case <pat> [if <guard>]:`). */
    VELO_AST_PATTERN,    /**< a match pattern; aux=velo_ast_pat_kind_t. CAPTURE/
                            STRUCT: text=name; LITERAL: a=literal expr; STRUCT/OR:
                            items=sub-patterns. A dotted STRUCT pattern
                            (`mod.Name(…)`, a sum variant from an imported module)
                            also sets a=the module IDENT, like a dotted type.
                            WILDCARD: none. STRUCT: the checker also stamps
                            resolved_decl to the matched STRUCT_DECL (see that
                            field's own doc). A CAPTURE also gets rtype = the
                            type it is matched against (set via
                            record_node_type, like any other expression). A
                            STRUCT rewritten from a variant pattern
                            (`V as v` over a sum) has b = the CAPTURE that
                            binds the matched object itself, NULL otherwise. */
    VELO_AST_BREAK,      /**< exit the innermost enclosing loop, or the loop
                            named by `text` (`break name`, like the Domain
                            name of `spawn … inside d` — compile-time-only,
                            no binding). text=NULL for an unlabeled break. */
    VELO_AST_CONTINUE,   /**< skip to the next iteration of the loop, or of the
                            loop named by `text` (`continue name`,
                            same convention as VELO_AST_BREAK). text=NULL for
                            an unlabeled continue. */
    VELO_AST_PASS,     /**< `pass` — a statement that does nothing, on purpose.
                          The language has no empty block (an unindented body is
                          a parse error), so this is how a branch is left
                          deliberately empty — and it is what makes a bare
                          STRING statement unambiguously DEAD, which the checker
                          lints. (no slots) */
    VELO_AST_META_IF,  /**< `@if <cond>:` / `@elif` / `@else` — the COMPILE-TIME
                          conditional, a statement like any other. Same slots as
                          VELO_AST_IF (a=cond, b=then block, c=else branch: a
                          chained VELO_AST_META_IF for `@elif`, a VELO_AST_BLOCK
                          for `@else`, or NULL). The condition is folded by the
                          type check and the live arm's statements are SPLICED
                          into the enclosing block; the rest is ORPHANED onto the
                          program (@c owned) — so NO BACKEND EVER SEES THIS
                          NODE, and the dead arm is never even type-checked. Its
                          `@` says exactly that: this is decided before the
                          program runs. */
    VELO_AST_META_FOR, /**< `@for f in @fields(T):` — COMPILE-TIME unrolling, a
                          statement like any other. text=loop var name, b=the
                          `@fields(T)` meta iterable, c=body block. The type
                          check enumerates the struct's fields and, for each,
                          SPLICES a clone of the body into the enclosing block
                          with `f` substituted by that field's name (a string
                          literal); the `@for` node and per-iteration source
                          blocks are ORPHANED onto the program (@c owned) — so
                          NO BACKEND EVER SEES THIS NODE. Like `@if`, it
                          introduces no scope. */
    VELO_AST_META_QUOTE, /**< `@quote:` (a BLOCK of statements) / `@quote(e)`
                          (a single EXPRESSION) — a macro system TEMPLATE
                          (docs/macros-design.md, DEC-MACRO-2/3): the body of
                          a `@macro` task, parsed but never executed as
                          ordinary code. flag=true for the block form (b=the
                          quoted BLOCK), false for the expression form (a=the
                          quoted expression). Only legal as a `@macro` task's
                          `return` value; the type check's macro EXPANDER
                          clones it per invocation, renames every binder it
                          introduces to the unforgeable `___X___<n>` joint
                          (hygiene — a name a source identifier cannot spell),
                          fills each hole (a bare reference to one of the
                          macro's own parameters, or an explicit
                          `@splice(param)`) with the invocation's argument
                          AST, stamps the invocation's position onto every
                          template-authored node, and SPLICES the result at
                          the call site — so, like `@if`/`@for`, NO BACKEND
                          EVER SEES THIS NODE. */
    VELO_AST_SLEEP,      /**< a=duration expression (sleep <dur>). */
    VELO_AST_WITH,       /**< a=optional SCOPE DEADLINE expr (ms; NULL or a
                              None literal = an unbounded Domain: ask
                              velo_ast_with_deadline), text=domain var
                              name, b=body block, c=optional
                              `isolate=<expr>`, items=an
                              optional `memory=<expr>` and an optional
                              `session=` KWARG (velo_ast_with_session). The
                              checker requires literals of isolate and memory
                              (a size, or 0, at least VELO_MEMORY_BUDGET_FLOOR)
                              and copies them onto `flag` and `ival`, the
                              fields a backend reads; it wraps an `os.Session`
                              session value in its `_id` read (the KWARG's
                              `flag`), which a backend evaluates. */
    VELO_AST_SPAWN,      /**< a=call expr, text=domain name (spawn … inside d),
                            b=an optional `priority <expr>` band OVERRIDING the
                            callee's `@priority` for this one spawn (NULL when
                            absent). An expression yielding a future; a bare
                            `spawn` statement is this wrapped in an EXPR_STMT (its
                            future discarded). */
    VELO_AST_SELECT,     /**< items = case/readable/timeout arms; run the first
                            ready arm. (A select over futures stands inside a
                            Domain block; one with only a readable arm, anywhere.)
                          */
    VELO_AST_CASE,       /**< text=bind name, a=future expr, b=body block
                            (case <name> = await <future>:); c=the TYPE node
                            `TaskFault` of the fault view (case <name> =
                            await <future> ! TaskFault:), else NULL. */
    VELO_AST_TIMEOUT,    /**< a=duration expr, b=body block (timeout <dur>:). */
    VELO_AST_READABLE,   /**< a=handle expr (a Socket or TlsConn NAME), b=body
                            block (`case readable(<name>):`): the
                            arm fires when a read of the handle would not
                            block. flag=1 when the handle is a TlsConn (set by
                            the checker; both backends read it). Binds
                            nothing. */
    VELO_AST_CANCEL,     /**< text=domain name (`d.cancel()`). Cooperatively
                              terminates the block's outstanding children; the
                              block still JOINS them at its end, so this bounds
                              the work, not the scope. */
    VELO_AST_DEL,        /**< `del d[k]`: a = the INDEX target (its a = the
                              Dict, b = the key). Removes the entry; a missing
                              key faults as the read `d[k]` does, so every
                              walker that treats a as a read sees the fault. */
    VELO_AST_TRANSACTION, /**< `with d.transaction():` (a shared Dict /
                              shared Set transaction block,
                              docs/shared-collections-transactions.md
                              §4): a = the collection expression (`d`),
                              b = the body block. The body reads one
                              snapshot, buffers its writes and commits
                              them atomically at its end, re-running
                              when a key it read changed. */
    VELO_AST_RAISE,       /**< a=value expression (raise <expr>). */
    VELO_AST_EXPR_STMT,   /**< a=expression; flag = an explicit discard
                             `_ = e` (velo_ast_assign_to_discard), which the
                             checker never refuses as a dropped failure. */

    VELO_AST_IDENT,   /**< text=identifier. */
    VELO_AST_INT,     /**< text=digits. */
    VELO_AST_FLOAT,   /**< text=float literal. */
    VELO_AST_STRING,  /**< text=string literal (including quotes). */
    VELO_AST_CHAR,    /**< text=char literal '…' (one code point, incl. quotes).
                       */
    VELO_AST_BYTES,   /**< text=bytes literal b"…" (incl. the prefix and quotes;
                         the parser validated the body, both backends re-decode
                         it with velo_lang_bytes_unescape). Its own kind, the
                         CHAR precedent: a distinct static type (`bytes`) gets a
                         distinct node, so the checker never sniffs a lexeme. */
    VELO_AST_FSTRING, /**< text=f-string literal (including f"…"). */
    VELO_AST_DURATION, /**< text=duration literal, e.g. 50ms. */
    VELO_AST_BOOL,     /**< flag = value (true/false). */
    VELO_AST_NONE,     /**< the None literal. */

    VELO_AST_BINARY, /**< a=left, b=right, op = the operator token kind. */
    VELO_AST_CHAIN,  /**< a comparison chain `a < b == c in d`: Python's
                        `a < b and b == c and c in d` with each operand
                        evaluated once, left to right, short-circuiting.
                        aux = the number of comparisons n (>= 2; a lone
                        `x in range(lo, hi)` is a range tail with operands
                        x, lo, hi and codes IN, IN);
                        ival packs comparison i's VELO_AST_CHAIN_OP_* code in
                        bits [3i, 3i+2]; items[0..n] = the operands. The
                        checker LINKS the chain (velo_ast_chain_linked):
                        items[n+1+i] = comparison i as an ordinary
                        comparison over VELO_AST_CHAIN_REF leaves (a
                        literal operand is cloned instead), checked and
                        rewritten like any comparison. A backend evaluates
                        the referenced operands in order and each link after
                        its right operand. op = VELO_TOK_KW_IN marks a
                        RANGE TAIL, `a < x in range(lo, hi)`: the last two
                        operands are the range's bounds, the last two
                        codes are both `in` (or both `not in`), and the
                        checker links the first of those two comparisons to
                        True and the second to `lo <= x and x < hi`
                        (negated for `not in`); else op is 0. */
    VELO_AST_UNARY,  /**< a=operand, op = the operator token kind. */
    VELO_AST_AWAIT, /**< a=future expr (await <expr>): yield its resolved value.
                       Lowers onto velo_future_await. */
    VELO_AST_CALL,  /**< a=callee, items=arguments (a positional expr, or a
                       VELO_AST_KWARG for a `name=value` keyword argument). */
    VELO_AST_KWARG, /**< a keyword argument `name=value`: text=name, a=value. */
    VELO_AST_LAMBDA,    /**< `lambda p0, …: expr` — an anonymous function value.
                           items=VELO_AST_PARAM nodes (untyped), a=body expression.
                         */
    VELO_AST_FUNC_TYPE, /**< a function type `(T0, …) -> R`: items=param type
                           nodes, a=return type node, aux=the `mut` parameter
                           positions (`(mut T0) -> R`: bit i set, -1 = none),
                           ival=the written effects (`(T) parks -> R`:
                           VELO_LANG_FX_* bits, 0 = pure). Only in type
                           position. */
    VELO_AST_ATTR,      /**< a=base, text=attribute name (base.name). */
    VELO_AST_INDEX,     /**< a=base, b=index expr (base[index]); items = the
                           EXTRA arguments of a multi-argument bracket
                           (`f[8, 4]` -> b=8, items=[4]), empty for every
                           ordinary subscript. A non-empty `items` is only ever
                           an explicit generic instantiation,
                           which the CHECKER resolves away — an INDEX that
                           reaches a backend always has items empty. */
    VELO_AST_SLICE,     /**< a=base, b=start (or NULL), c=stop (or NULL):
                           base[start:stop]. Either bound may be omitted.
                           items[0] = step (absent = none): a second `:step`
                           segment, base[start:stop:step]
                           — no struct change, `items` was unused by SLICE
                           before this. */
    VELO_AST_LIST,      /**< items = elements ([a, b, c]). */
    VELO_AST_TUPLE,     /**< items = elements ((a, b, c)); a fixed-arity,
                           immutable product (one static type per position).
                           VM-runtime-identical to a list. */
    VELO_AST_DICT, /**< items = alternating key, value (k0,v0,k1,v1,…); empty =
                      `{}`. */
    VELO_AST_SET, /**< items = elements ({a, b, c}); no colons. `{}` is an empty
                     DICT, so an empty set is `set()`. */
    VELO_AST_COMPREHENSION, /**< a=element/key expr, b=dict value expr or NULL,
                              c=iterable, text=loop var, items[0]=filter cond
                              (or empty), aux=kind (0 list / 1 set / 2 dict).
                              ival=the count of tuple targets the parser
                              desugared (`for k, v in it`: text names the
                              first, each read is a position of it), 0 for
                              one. flag=genexp-born: a generator expression
                              the parser made a call's sole argument, which
                              the checker admits only for the builtin
                              sum/min/max/set and str's join (a multi-`for`
                              one's mark is on the comprehension under the
                              `_flatten` calls).
                              E.g.
                              `[e for x in it if c]`. */

    /* The error-model surface (docs/lang/error-model.md), appended to keep
     * the earlier kinds' values (the SUM/CHAR convention in type.h). */
    VELO_AST_ERRUNION_TYPE, /**< `T ! E1 | E2` in a RETURN annotation: a = the
                               ok TYPE, items = the error TYPE names (each a
                               declared `error struct`). Only the checker reads
                               this kind — backends read the recorded rtype. */
    VELO_AST_FAIL,          /**< `fail <expr>`: return the error value from a
                               fallible task. a = the error expression. */
    VELO_AST_TRYPROP,       /**< postfix `<expr> !`: if the value is one of the
                               expression's error variants, return it from the
                               enclosing task; else narrow to the ok type.
                               a = the expression. */
    VELO_AST_DEFER,         /**< `defer:` / `errdefer:`: b = the body BLOCK,
                               flag = errdefer (runs only on error-propagation
                               exits). Slice 1: task/method body top level
                               only. */
    VELO_AST_INVARIANT,     /**< A struct INVARIANT clause: b = the predicate
                                   over `self`; a = the DERIVED form's base TYPE
                                   node (`struct X = Base where ...`), or NULL
                                   for the trailing-`where` form; flag = the
                                   derived form's fields are cloned in, so the
                                   expansion is idempotent. Held in a
                                   STRUCT_DECL's unused `a` slot, so it never
                                   appears in a PROGRAM's `items` and no
                                   backend sees it. */
    VELO_AST_COND,          /**< `X if C else Y` — a conditional EXPRESSION
                               (DEC-TERN-1..3, docs/lang/README.md).
                               Same field roles as VELO_AST_IF's cond/then/else
                               triple, deliberately, since it is the same
                               three-way shape read as a value instead of run
                               as a statement: a=cond, b=then (the value when
                               `cond` is true), c=else (the value otherwise —
                               itself a VELO_AST_COND for a chained
                               `a if c1 else b if c2 else d`, right-associative,
                               or any other expression). Both the checker and
                               each backend must see this as an EXPRESSION
                               node, never spliced into a statement list the
                               way VELO_AST_IF is — it never appears in a BLOCK's
                               `items`. */
    VELO_AST_CHAIN_REF,     /**< a read of operand aux of the innermost
                               enclosing CHAIN, inside one of its links
                               (see VELO_AST_CHAIN); minted by the checker,
                               so no parsed tree and no macro holds one. Its
                               value is the operand's, evaluated once. */
    VELO_AST_OPTIONAL_TYPE, /**< `T | None` in any type position
                               (docs/optional-design.md DEC-OPT-1): a = the
                               held type. Its own kind, not a flag on TYPE,
                               so every reader that does not know it fails
                               loud. */
    VELO_AST_RECV_ARM,      /**< a `select` arm `case <text> = recv(<a>):`:
                               text=bind name, a=the channel (a plain NAME),
                               b=body block. Fires when the channel holds a
                               value (bound to text, the element type) or is
                               closed and drained (a fault, as `recv`).
                               Appended last. */
} velo_ast_kind_t;

/** A comparison's code in a VELO_AST_CHAIN's packed @c ival. */
typedef enum velo_ast_chain_op {
    VELO_AST_CHAIN_OP_LT = 0,
    VELO_AST_CHAIN_OP_LE = 1,
    VELO_AST_CHAIN_OP_GT = 2,
    VELO_AST_CHAIN_OP_GE = 3,
    VELO_AST_CHAIN_OP_EQ = 4,
    VELO_AST_CHAIN_OP_NE = 5,
    VELO_AST_CHAIN_OP_IN = 6,
    VELO_AST_CHAIN_OP_NOT_IN = 7,
} velo_ast_chain_op_t;

/** Most comparisons in one chain (3 bits each in a 64-bit @c ival). */
#define VELO_AST_CHAIN_MAX 15

/** The kind of a match pattern (VELO_AST_PATTERN @c aux). */
typedef enum velo_ast_pat_kind {
    VELO_AST_PAT_WILDCARD = 0, /**< `_` — matches anything, binds nothing. */
    VELO_AST_PAT_CAPTURE = 1,  /**< a bare name — matches anything, binds it. */
    VELO_AST_PAT_LITERAL = 2,  /**< a literal / enum value — matches by `==`. */
    VELO_AST_PAT_STRUCT =
        3,                     /**< `Name(p0, …)` — a struct of that type, its
                                  fields matched positionally by the sub-patterns. */
    VELO_AST_PAT_OR = 4,       /**< `p0 | p1 | …` — matches any alternative:
                                  literals, struct patterns, or over a tuple
                                  subject tuple patterns (of literals,
                                  captures, struct patterns and `_`); every
                                  alternative binds the same names at the same
                                  types. */
    VELO_AST_PAT_SEQUENCE = 5, /**< `[p0, p1, …]` — a list/tuple of exactly that
                                  many elements; items = the sub-patterns. */
    VELO_AST_PAT_MAPPING = 6,  /**< `{k0: p0, …}` — a dict containing each key;
                                  items = alternating key expr, value pattern. */
    VELO_AST_PAT_REFINE =
        7 /**< `<Type> as <name>` — matches
                   when the subject satisfies refinement @c
                Type's predicate, binding it under @c name AT
             THE    REFINEMENT TYPE. text=the bound name, a=the
                   type node (so a dotted `mod.Pos` resolves
             like    any other annotation).

                   IT BINDS EXACTLY LIKE A CAPTURE, and the
                   predicate is not a new kind of pattern
             TEST:    the checker clones it, substitutes the
             bound    name for `self`, and conjoins it onto the
                   arm's GUARD — machinery both backends
             already    run. So a backend needs only to bind the
             name,    and no backend learns what a refinement is
                   (slice 1's erasure invariant).

                   @c flag records that the splice has
             happened.    The check's entry points are
             self-sufficient    by contract, so ONE AST MAY BE
             CHECKED TWICE    (the VM-oracle-then-codegen path) —
             without    the bit the second check would conjoin
             the    predicate a second time. Same problem, and
             the    same answer, as the @c derived bit on
                   velo_ast_node (declared with that struct's
                   fields, below). */
} velo_ast_pat_kind_t;

/** Which front-end rewrite made a worker task (TASK_DECL @c body_rewrite). */
typedef enum velo_ast_body_rewrite {
    VELO_AST_BODY_NONE = 0,         /**< not a worker */
    VELO_AST_BODY_SLICE_OFFSET = 1, /**< `f(xs[k:])` reads xs by offset */
    VELO_AST_BODY_ACCUMULATOR = 2,  /**< `p + f(x)` carries the prefix */
} velo_ast_body_rewrite_t;

/** The kind of a parameter (VELO_AST_PARAM @c aux). */
typedef enum velo_ast_param_kind {
    VELO_AST_PARAM_NORMAL =
        0, /**< an ordinary positional-or-keyword parameter. */
    VELO_AST_PARAM_VARARG =
        1,                    /**< `*args` — collects extra positional args into
                                 a list (its @c a annotates the element type). */
    VELO_AST_PARAM_KWARGS = 2 /**< `**kwargs` — collects extra keyword args into
                                 a dict (its @c a annotates the value type). */
} velo_ast_param_kind_t;

/** The collection a comprehension builds (VELO_AST_COMPREHENSION @c aux). */
typedef enum velo_ast_comp_kind {
    VELO_AST_COMP_LIST = 0, /**< `[e for x in it]` */
    VELO_AST_COMP_SET = 1,  /**< `{e for x in it}` */
    VELO_AST_COMP_DICT = 2  /**< `{k: v for x in it}` */
} velo_ast_comp_kind_t;

/** The bit width of a TASK_DECL's `rx_params` (the receive summary): a
 * receiving parameter past it makes the program untrackable. */
#define VELO_AST_RX_MAX_PARAMS 32u

/* velo_ast_call_kind_t: velo/lang/ast_call_kind.h. */

/**
 * @brief Is @p call_kind an operation on an existing shared collection (the
 *        handle at items[0]), not a construction?
 */
bool velo_ast_call_kind_is_shared_op(int32_t call_kind);

/**
 * @brief Is @p call_kind an op on a served Dict: one request and one reply,
 *        so the call PARKS (the waits census, the park hoist, both
 *        backends' park sites)? False for SERVED_NEW / SERVED_OF.
 */
bool velo_ast_call_kind_is_served_op(int32_t call_kind);

/** The `ival` of a `served`-qualified TYPE node (its `flag` is set too, so
 *  a reader of the bare flag sees a qualified type). */
#define VELO_AST_TYPE_SERVED 1

/**
 * @brief Is @p call_kind one of the TWO matmul spellings — `a.matmul(b)` or
 *        `a.matmul_accel(b)`?
 *
 * A NAMED PREDICATE because the condition is read at FOUR sites on three axes,
 * and a drifted copy is exactly the defect class this repo has paid for twice:
 *
 *   - `compiler.c`'s kernel arm — which opcode to emit, and whether to compile
 *     a second operand;
 *   - `codegen.c`'s kernel arm — which `velo_cgtensor_*` to name, and whether
 *     to lower a second operand;
 *   - `codegen_gate.c`'s kernel arm — whether the operand must be a native
 *     tensor. **This is the one that matters**: a gate that admitted only
 *     `matmul` would decline every program that wrote `matmul_accel`.
 *
 * The two kinds differ in exactly one thing — whether the emitted call may let
 * the delegation seam answer — and NOTHING above depends on that. The one site
 * that does depend on it tests for `..._ACCEL` directly, on purpose, so that a
 * reader can see where the difference actually is.
 *
 * @param call_kind a node's @c aux, as the recorded @ref velo_ast_call_kind_t.
 */
static inline bool
velo_ast_call_is_matmul(int32_t call_kind)
{
    return call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MATMUL ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MATMUL_ACCEL;
}

/**
 * @brief Is @p call_kind `relu()` or `abs()`: the two elementwise kernels with
 *        an integer arm as well as a float one?
 *
 * Read at every site that would test `VELO_AST_CALL_BUILTIN_TENSOR_RELU` alone
 * (the VM dispatch, the fusion walks, the native gate and emitter, the borrow
 * walk): the two share one shape and differ only in the scalar function.
 */
static inline bool
velo_ast_call_is_tensor_relu_or_abs(int32_t call_kind)
{
    return call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_RELU ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ABS;
}

/**
 * @brief Is @p call_kind one of the elementwise transcendental kernels —
 *        `exp`/`log`/`sigmoid`/`tanh`/`erf`/`gelu` (either form)?
 *
 * A NAMED PREDICATE for the same reason @ref velo_ast_call_is_matmul is one:
 * the condition is read at every site that would test `n->aux ==
 * VELO_AST_CALL_BUILTIN_TENSOR_RELU` alone — compiler.c's VM dispatch and its
 * `build_fuse_steps`, codegen_stmt_fuse.c's emitter arm and its
 * `fuse_scalar_expr`,
 * codegen_gate.c's gate, and `velo_ast_fuse_node_ok`'s own CALL arm (ast.c) —
 * and a drifted copy at even one of them is the gate/emitter or VM/native
 * divergence class this repo has already paid for twice. These kernels all
 * share the shape RELU has (a bare, zero-argument method call on an array
 * receiver), so they are handled by widening RELU's own conditions rather
 * than by one new condition each.
 *
 * @param call_kind a node's @c aux, as the recorded @ref velo_ast_call_kind_t.
 */
static inline bool
velo_ast_call_is_tensor_unaryfn(int32_t call_kind)
{
    return call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_EXP ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_LOG ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SIGMOID ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TANH ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ERF ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_GELU ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_GELU_TANH ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SQRT ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_LOG2 ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_LOG10 ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_LOG1P ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_EXPM1 ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_EXP2 ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SIN ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_COS ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TAN ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ASIN ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ACOS ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ATAN ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SINH ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_COSH ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_FLOOR ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_CEIL ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TRUNC ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_RSQRT ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SQUARE ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SIGN ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ROUND ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SILU ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SOFTPLUS;
}

/**
 * @brief Is @p call_kind one of the neural-network kernels (tensorkern_nn.h:
 *        `softmax`, `layer_norm`, `rms_norm`, `take`, `max`, `argmax`,
 *        `top_k`, `normalize`, `maximum`, `minimum`)? Each returns a NEW
 * value; the borrow analysis (codegen_borrow.c) reads this to know none aliases
 * its receiver.
 */
static inline bool
velo_ast_call_is_tensor_nn(int32_t call_kind)
{
    return call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SOFTMAX ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_LAYER_NORM ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_RMS_NORM ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TAKE ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MAX ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ARGMAX ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TOP_K ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_NORMALIZE ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MAXIMUM ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MINIMUM;
}

/** @brief Is @p call_kind `maximum(u)` or `minimum(u)` — the elementwise
 *         binary kernels with a tensor receiver and one tensor-or-number
 *         operand? Read where the two backends dispatch them. */
static inline bool
velo_ast_call_is_tensor_maxmin(int32_t call_kind)
{
    return call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MAXIMUM ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MINIMUM;
}

/**
 * @brief Is @p call_kind one of the TWO axis-reducing kernels — `sum(axis=k)`
 *        or `mean(axis=k)` (classifier slice C5)?
 *
 * A NAMED PREDICATE for the same reason @ref velo_ast_call_is_matmul and
 * @ref velo_ast_call_is_tensor_unaryfn are: the condition is read at every
 * site that must widen its "bare zero-argument tensor call" arm into a
 * "receiver plus one `axis=` keyword" one — compiler.c's VM dispatch,
 * codegen.c's emitter arm and codegen_gate.c's gate — and a drifted copy at
 * even one of them is the gate/emitter (or VM/native) divergence class this
 * repo has already paid for twice. `sum` and `mean` differ only in ONE
 * flag (whether the reduced axis's accumulator is divided once before the
 * store), so they are handled by one arm at each site rather than two.
 *
 * @param call_kind a node's @c aux, as the recorded @ref velo_ast_call_kind_t.
 */
static inline bool
velo_ast_call_is_tensor_axis_reduce(int32_t call_kind)
{
    return call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SUM_AXIS ||
           call_kind == (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_MEAN_AXIS;
}

/**
 * @brief Which `velo_tensor_unary_op_t` (tensorkern.h) @p call_kind selects,
 *        for a call kind @ref velo_ast_call_is_tensor_unaryfn already proved
 *        true of.
 *
 * Returned as a plain `int` rather than the enum itself, matching
 * @ref velo_ast_tensor_binop's own header-weight reason: this header must not
 * include tensorkern.h just to name a few small integers, and every caller
 * already includes tensorkern.h to reach the kernel these select. The
 * ORDER is `velo_tensor_unary_op_t`'s own declaration order, asserted to match
 * it in ast.c.
 */
static inline int
velo_ast_tensor_unary_op(int32_t call_kind)
{
    switch (call_kind) {
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_LOG:
        return 1;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SIGMOID:
        return 2;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TANH:
        return 3;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ERF:
        return 4;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_GELU:
        return 5;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_GELU_TANH:
        return 6;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SQRT:
        return 7;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_LOG2:
        return 8;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_LOG10:
        return 9;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_LOG1P:
        return 10;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_EXPM1:
        return 11;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_EXP2:
        return 12;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SIN:
        return 13;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_COS:
        return 14;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TAN:
        return 15;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ASIN:
        return 16;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ACOS:
        return 17;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ATAN:
        return 18;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SINH:
        return 19;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_COSH:
        return 20;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_FLOOR:
        return 21;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_CEIL:
        return 22;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_TRUNC:
        return 23;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_RSQRT:
        return 24;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SQUARE:
        return 25;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SIGN:
        return 26;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_ROUND:
        return 27;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SILU:
        return 28;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_SOFTPLUS:
        return 29;
    case (int32_t)VELO_AST_CALL_BUILTIN_TENSOR_EXP:
    default:
        return 0;
    }
}

typedef struct velo_ast_node velo_ast_node_t;

/**
 * @brief Reflection field an `ATTR` node reads off a task's compiled info.
 *
 * `<taskname>.<field>` (where the base is a task's *code name*, not a value) is
 * compile-time reflection over its @ref velo_task_info_t. The checker writes
 * one of these (all < -1, disjoint from the >= 0 struct-field-index range and
 * the -1 "unused" marker) into the ATTR node's @c aux; both backends fold it to
 * a constant.
 */
typedef enum velo_ast_reflect {
    VELO_AST_REFLECT_NAME = -2, /**< .name -> the task's name (str). */
    VELO_AST_REFLECT_DESCRIPTION =
        -3,                      /**< .description -> docstring line (str).
                                  */
    VELO_AST_REFLECT_FLAGS = -4, /**< .flags -> derived flags (int). */
    /* An enum member `Color.RED` (base names an enum, not a value). The C
     * backend folds it to the C enum constant; the interpreters re-resolve the
     * member and ignore this. Written only during the recording check. */
    VELO_AST_ATTR_ENUM_MEMBER = -5,
    /* A dotted module member `math.sqrt` (base names an `import`ed module, not
     * a value) used AS A VALUE — a function value carrying the module task's
     * signature. A CALL `math.sqrt(x)` is resolved on the CALL,
     * not tagged here. Both backends re-resolve the member to its declaration
     * and emit that declaration's module-qualified name; a CONST member never
     * reaches a backend (it is folded in the checker). */
    VELO_AST_ATTR_MODULE_MEMBER = -6,
} velo_ast_reflect_t;

/** A growable list of child node pointers (params, args, statements, …). */
typedef struct velo_ast_list {
    velo_ast_node_t **items; /**< Child pointers (owned by the parent node). */
    size_t count;            /**< Number of children. */
    size_t cap;              /**< Allocated slots. */
} velo_ast_list_t;

/** One AST node. See @ref velo_ast_kind_t for the per-kind slot meaning. */
// AST node: the layout is pinned by velo_ast_size_pin below and documented
// field by field, so it is not reordered for padding
// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
struct velo_ast_node {
    velo_ast_kind_t kind; /**< What this node is. */
    uint32_t line;        /**< 1-based source line. */
    uint32_t col;         /**< 1-based source column. */

    const char *text;  /**< Borrowed name/literal slice (into the token source),
                          or NULL. NOT NUL-terminated; use @c text_len. */
    uint32_t text_len; /**< Length of @c text. */

    velo_ast_node_t *a; /**< Generic child 0 (see kind). */
    velo_ast_node_t *b; /**< Generic child 1 (see kind). */
    velo_ast_node_t *c; /**< Generic child 2 (see kind). */

    velo_token_kind_t op; /**< Operator (BINARY/UNARY/ASSIGN); a PARAM's
                             keyword-only marker (VELO_TOK_STAR); a CHAIN's
                             range tail (VELO_TOK_KW_IN); else 0. */
    bool flag; /**< Per-kind boolean: async task, bool literal, `mut`, a META's
                  ACTION form (`@name(…)`, vs a decorator's `@name[…]`), on
                  the root of an f-string's desugared expression that it CAME
                  FROM an f-string, on an IDENT callee PINNED to the builtin of
                  its name by a front-end synthesiser
                  (velo_ast_pin_builtin_callee), (a hole-less one desugars to a
                  plain STRING, otherwise indistinguishable from a written
                  literal), on an `assert`'s desugared `not` UNARY (it words
                  the checker's diagnostic only), on a genexp-born COMPREHENSION
                  (see its kind), and on a PROGRAM that the type checker already
                  MONOMORPHIZED it (the generics were cloned, rewritten, and
                  dropped — a later check of the same tree skips the rewrite
                  instead of repeating it). */

    bool library_check; /**< On a PROGRAM a query checks: read as a library,
                           so a generic nothing instantiates is no error. */
    bool test_runner;   /**< PROGRAM: loaded by velo_lang_load_tests. */
    bool test_siblings; /**< PROGRAM: query load keeping tests. */

    bool tparam_spelled; /**< On a clone's annotation substituted for a type
                            parameter: the source writes the parameter here,
                            not the type this node now spells. */

    bool str_append; /**< On a BINARY `+` of the left spine of `s = s + …`
                        (or `b.s = b.s + …`, `xs[i] = xs[i] + …`): the site is
                        an append onto the target
                        (velo_ast_stamp_str_append). Read by the str arm of
                        each backend and the exit plan's long-lived placement,
                        and only a hint: what an append does is sound for any
                        operands. */
    bool kw_ctor;    /**< On a struct-constructor CALL the checker rewrote from
                        keyword arguments into field order: it is a field
                        construction, never a derived-pair conversion
                        (check_struct_ctor). */

    int64_t ival; /**< An ENUM_DECL member IDENT's value (the full velo
                     `int` range); a WITH's memory budget. Zero otherwise. */

    int32_t aux; /**< Resolver annotation the type checker writes for a backend:
                    an ATTR node's resolved struct field index (>= 0), a
                    reflection sentinel (@ref velo_ast_reflect_t, < -1), or -1
                    if unused. */

    /* Set by the type checker's recording check with the ONE
     * declaration a by-name re-derivation would otherwise have to guess at —
     * closing the class where codegen or the VM re-DECIDED BY NAME what the
     * checker had already resolved (all trace
     * to it): a LOCAL function value shadowing a same-named task/builtin
     * was over-trusted by a bare string match downstream of the checker's
     * own (shadow-aware) resolution.
     *
     * Three node shapes carry it, each stamped at the checker's ONE site of
     * resolution for the case, never re-derived:
     *
     *   - CALL, exactly when @c aux == VELO_AST_CALL_USER_TASK (the kind
     *     @ref velo_ast_call_kind_t records): the resolved task TASK_DECL.
     *     check_task_sig_call (typecheck_sig_call.c) is the single site every
     * flat call, dotted module call, and generic-instantiation call funnels
     *     through, so it covers all three with one write. A SPAWN needs no
     *     field of its own for this: its callee IS this same CALL node
     *     (spawn->a), checked through the identical check_call path, so
     *     codegen's spawn_target_decl (which delegates to callee_task_decl)
     *     reads the identical stamp.
     *   - IDENT, or a MODULE-MEMBER ATTR (@c aux ==
     *     VELO_AST_ATTR_MODULE_MEMBER), in a VALUE position (never a CALL's
     *     callee — that is the CALL case above): set to the referenced
     *     TASK_DECL exactly when the name resolves to a BARE task
     *     reference (`f = triple`, `m.f` as a value) rather than a
     *     local/param/const — which is exactly the case that must NOT be
     *     read back as a task value. typecheck_expr.c's plain VELO_AST_IDENT
     *     check_expr_impl arm (and the dotted ATTR-value twin) resolve a
     *     name through sym_find (local/param) FIRST, and only fall through
     *     to a bare-task lookup when that comes back empty — so a local
     *     closure shadowing a same-named task leaves this NULL, never a
     *     stale decl.
     *   - The base IDENT of a REFLECTION ATTR (`<taskname>.__flags__` /
     *     `.__doc__` / `.__name__` — the ATTR's own @c aux is one of the
     *     `VELO_AST_REFLECT_*` sentinels): set on the ATTR's
     *     @c a, to the resolved TASK_DECL. Same rule as the IDENT-value
     *     case above (sym_find first, a bare task lookup only when that is
     *     empty — reflection's own base can never be a local, so this is
     *     always the fall-through arm), stamped once at typecheck_expr.c's
     *     reflection arm rather than left for codegen's find_task_by_name
     *     to re-derive by name a second time.
     *   - A STRUCT match PATTERN (`VELO_AST_PATTERN`, @c aux ==
     *     `VELO_AST_PAT_STRUCT`): set to the resolved
     *     STRUCT_DECL, whether the pattern is flat (`Name(…)`) or dotted
     *     (`mod.Name(…)`, a sum variant from an imported module) — one
     *     stamp covers both, since check_pattern resolves both shapes to
     *     the same local before continuing. Read by codegen.c's
     *     `pattern_struct_decl`, the ONE place the native gate and emitter
     *     agree which struct a pattern names, instead of its own by-name
     *     scan on every call.
     *   - A struct CONSTRUCTOR CALL (@c aux == `VELO_AST_CALL_STRUCT_CTOR`,
     *     flat `Name(…)` or dotted `mod.Name(…)`): the
     *     constructed STRUCT_DECL (a monomorphized clone once
     *     retarget_struct_uses has run). An invariant / derived-pair
     *     constructor the checker rewrites into the minted task is a
     *     USER_TASK call instead, and carries that TASK_DECL.
     *   - An enum member ATTR (@c aux == `VELO_AST_ATTR_ENUM_MEMBER`, flat
     *     `Color.RED` or dotted `mod.Color.RED`): the
     *     ENUM_DECL the base names.
     *   - Each variant IDENT of the anonymous SUM_DECL the checker mints
     *     for a multi-error union (`! A | B`): that variant's
     *     error STRUCT_DECL — stamped at the mint on EVERY check (the node
     *     is the checker's own, minted from exactly that decl), since the
     *     variant's bare name does not identify it outside its module.
     *
     * NULL otherwise: the CALL's @c aux is some other kind (a builtin has
     * no decl to point at), no check has run, or (IDENT/ATTR) the name
     * resolved to something other than a bare task reference.
     *
     * Read this INSTEAD of re-deriving a callee, a bare-name value, or a
     * struct pattern's struct by a fresh name lookup wherever the recording
     * check has run — codegen.c's callee_task_decl / ident_value_task_decl /
     * module_value_task_decl / pattern_struct_decl are the chokepoints, and
     * each keeps a name-based fallback ONLY for a hypothetical caller that
     * hand-built a node's @c aux/@c rtype without ever running the checker
     * (unreached in production: codegen_emit's velo_lang_typecheck_types
     * recording check always runs before any gate or emitter does — see
     * codegen_program.c's `codegen_emit`). The VM's compiler.c reads it too
     * (TASK_FN and its PAT_STRUCT arm, CTOR_DECL, the `!`
     * variants and the enum member fold), by name only on the
     * program-less velo_lang_compile_task. A monomorphized clone's whole-struct
     * copy (velo_ast_clone) carries this over as a STALE pointer (unlike @c
     * rtype, which that same copy clears outright and leaves for re-
     * inference) — but the clone's own body is unconditionally re-checked
     * after Pass 1.5, and that re-check re-stamps every CALL/IDENT/ATTR/
     * PATTERN node this field is ever read from before codegen runs, so the
     * stale copy is never actually observed.
     *
     * See docs/lang/resolved-ast.md for the full field x kind x
     * writer x reader contract this node carries, enforced by
     * @ref velo_ast_verify_resolved. */
    const struct velo_ast_node *resolved_decl;

    /* Set by the recording check on a name no backend needs resolved: an
     * annotation's TYPE node (struct, protocol, enum, sum, refinement) and a
     * reference to a `const`, which survives the fold that rewrites the node
     * into its literal. The one exception to "the recording check": the
     * callee of a call written on a type (`P.make(...)`, `Mode.of(n)`) is
     * stamped with that type by the checker's rewrite itself, on the first
     * check of any kind (record_named_decl would miss it: a later recording
     * check meets the rewritten IDENT and never re-enters the rewrite), so a
     * clone of a rewritten call carries none. Read only by the compiler
     * queries, except a SUM variant's IDENT: every check stamps it, and the
     * checker's sum-to-protocol rule reads it (sum_satisfies_protocol).
     * velo_ast_clone clears it: a clone is checked for its own stamps, and a
     * folded const's value must not carry the names it was computed from to
     * each use. */
    const struct velo_ast_node *named_decl;

    /* Set by every check: this expression's resolved static type, allocated
     * in the velo_lang_typeinfo_t arena and valid only while that arena lives
     * (kept alive across a VM run). Cleared again when the check returns
     * without handing the arena over (velo_lang_typecheck, a NULL out_types,
     * a failed check). NULL then, or for a non-expression node.
     * Read by the C code generator AND the VM, which bakes it at compile
     * time to stay tag-free. */
    const struct velo_lang_type *rtype;

    /* Set by the type checker on an int-typed expression whose value flows into
     * a native scalar float slot (a `float` local / param / struct field /
     * return value assigned an int — an implicit int->float widening). The
     * interpreters convert the value to a float eagerly at this node so the
     * slot holds a float-tagged value, matching the C backend (a plain C
     * int->double conversion). Without it a float slot could keep an int tag,
     * so `x: float = 3; return x` would yield int 3, diverging from
     * codegen's 3.0. Codegen ignores this flag (C does the conversion for it).
     * Boxed container elements are deliberately NOT marked (see mark_widen in
     * typecheck_expr.c). */
    bool widen_float;

    /* Set by the type checker on an IDENT read of a `T | None` local proved
     * present on its path (the `present` flow fact): the read is typed T and
     * a backend reads the payload out of the optional. Read ONLY through
     * velo_ast_read_unwraps. On a match arm's top-level PATTERN over a
     * `T | None` subject: the pattern matches a present subject's payload
     * (velo_ast_pattern_unwraps). */
    bool unwraps_optional;

    /* Set by the checker's @derive synthesis on the method it INJECTS into a
     * struct's method container (derive_inject). The check's entry points are
     * self-sufficient by contract, so one AST may be checked twice (the
     * VM-oracle-then-codegen path does exactly that) — and the injected method
     * survives the first check. This bit is what lets the duplicate-method
     * guard tell "we synthesized this on a previous check, succeed
     * idempotently" from "the user hand-wrote one, a real conflict". A clone
     * inherits it through velo_ast_clone's whole-struct copy, which is right:
     * a monomorphized struct's derived method is still derived.
     * Also set on the snapshot copy CALL the checker wraps round a shared
     * operand a whole read takes (tc_shared_snapshot_slot), which tells it
     * from a `.copy()` the program wrote: only the wrapper is read in place
     * (velo_lang_shared_list_in_handle, _slice_handle).
     * Also set on the IMPORT the loader synthesizes for a module's implicit
     * `from prelude import ...` (loader.c load_prelude): it resolves like a
     * written import, and a tool that lists a module's imports skips it.
     * Also set on the callee ATTR of a `@property` read the checker rewrote
     * into a call (typecheck_class.c), which an explicit call may not be.
     * Also set, with @c aux VELO_AST_ATTR_ENUM_MEMBER and @c resolved_decl,
     * on the enum-member ATTR a keyword construction copies in for a skipped
     * field's default (typecheck_sig.c): resolved in the struct's module,
     * never looked up again at the call site.
     * Also set on a field-read ATTR the checker writes (Domain's
     * `session=s` read as `s._id`, typecheck_types_diag.c): a `_`-private
     * field read the program did not write, admitted from any module
     * (tc_field_reachable). */
    bool derived;

    /* ENUM_DECL only: the checker saw a value of this enum rendered NESTED (in
     * a container, a tuple or an optional) by `print` or `str`, so the render
     * calls its minted name task although no source names it; the prune
     * (prune.c) keeps that task for it. Set, never cleared. */
    bool rendered;

    /* WHICH MODULE this node belongs to, stamped by the loader when it merges
     * (see @c velo_lang_load_file). The merge keeps declarations, not modules,
     * so this is what survives of a declaration's origin — and it is what makes
     * `from X import a` an actual SCOPE rather than a spelling check: a name
     * resolves only from its own module, or where it was imported.
     *
     * On a DECL (task/struct/protocol/enum/sum, and a struct's methods): the
     * module that declares it. On an IMPORT node: the module that WROTE the
     * import, with @c import_from naming the module it pulls from.
     *
     * 0 is the main module, and is also the default — a program that never went
     * through the loader (a single file, or a directly-parsed test case) has
     * every node at 0, so everything is one module and everything is visible.
     * That is why this is stamped for EVERY module including the main one,
     * rather than left unset like @c mod_doc's NULL-means-main.
     *
     * A monomorphized clone inherits its generic's module through
     * velo_ast_clone's whole-struct copy — which is what it should do. */
    uint16_t mod_id;

    /* IMPORT only: the @c mod_id of the module being imported FROM (the loader
     * resolves the import's module name to it). With @c items — the imported
     * names, EMPTY meaning `import *` — this is the whole of one import's
     * contribution to the visibility matrix the checker builds. */
    uint16_t import_from;

    /* IMPORT only: the module path's C spelling (`gpu___P___cuda`,
     * velo_mangle_module_path), set by the loader for a PACKAGE path and
     * owned by its file record; NULL when it equals @c text (a one-word
     * module). A string field rather than a child node, so no AST walker
     * meets it as a name. Read through velo_ast_import_c_path. */
    uint32_t c_path_len;
    const char *c_path;

    /* Set by the type checker's `@macro` expander on every node
     * a macro's `@quote` template or procedural output contributed to the
     * tree — NULL for ordinary source. It is the ONE origin coordinate the
     * tree carries: which macro was invoked, where the CALL that expanded it
     * sits (its own line/col/module, which may itself be inside ANOTHER
     * expansion — its `parent` chains outward, innermost first), so a
     * diagnostic raised deep in a template can both (a) report the
     * TEMPLATE's own position — @c tmpl_line/@c tmpl_col below, alongside
     * this expansion's own macro module — and (b) name every enclosing
     * expansion as a trailing chain of notes. Opaque here on purpose: only
     * the checker (typecheck.c's translation unit) defines `struct
     * velo_macro_expansion` and reads its fields; every other reader only
     * ever copies the pointer.
     *
     * @c line/@c col themselves are the CALL site, not the template — the
     * template's coordinates would break every OTHER consumer (the codegen
     * fault-site table, the VM's position table read by
     * `velo_chunk_position`/the debugger, `--why-not-native`, meta.c's
     * deprecation warnings): a runtime fault or a lint at a template's
     * line names a line in a macro library, not one reachable in the caller's
     * own file (and may not even exist there). So @c line/@c col are stamped
     * with the call's position exactly as every other @ref
     * velo_ast_stamp_position caller does, and @c tmpl_line/@c tmpl_col below
     * carry the template's own position for the checker's OWN diagnostics
     * (tc_fail/tc_note) to prefer instead.
     *
     * SHARED, not deep-cloned, by velo_ast_clone's whole-struct copy: a clone
     * of an already-expanded node (a generic instantiation over macro-
     * produced code, say) is still part of the SAME expansion, so the frame
     * it points to is unchanged. Owned by the PROGRAM's own frame pool (@c
     * frame_pool below), never by one typecheck call alone — see that
     * field's own doc for why (a re-check of the same
     * tree, the VM-then-codegen pattern every codegen-parity case runs, reads
     * an already-tagged node's @c expanded_from long after the FIRST check
     * that minted it would have returned). */
    const struct velo_macro_expansion *expanded_from;

    /* The TEMPLATE's own line/col, captured by @ref
     * velo_ast_stamp_expansion at the moment it tags @c expanded_from —
     * i.e. before the template tier's subsequent @ref velo_ast_stamp_position
     * call overwrites @c line/@c col to the invocation's position. Meaningful
     * only when @c expanded_from is non-NULL; zero otherwise. For the
     * procedural tier (macro_expand_procedural), which never moves @c
     * line/@c col in the first place, this ends up equal to them — a freshly
     * minted node already anchors on the call site, and a carried-through
     * (Opaque) argument node keeps its own real source position either way,
     * so there is no separate "template" coordinate to prefer there. */
    uint32_t tmpl_line;
    uint32_t tmpl_col;

    /* A MONOMORPHIZED CLONE (`ident__int`), synthesized by the front end. Such
     * a name is in NO module's source and no import list, so it is exempt from
     * the import scope (@ref velo_ast_visible_from) — the call it was made for
     * was scope-checked before monomorphization retargeted it here, and a
     * backend re-checking the rewritten tree must not now reject it. Its
     * @c mod_id still says the generic's module, which is what its BODY
     * resolves in. Distinct from @c prog_owned, which is about who FREES the
     * node and is also set on the generic original that mono drops. A
     * checker-minted `Mock[P]` struct carries it too (in no import list). */
    bool mono_clone;

    /* TASK_DECL or STRUCT_DECL minted by the front end: its name as WRITTEN
     * (`max[int]`, `Box[int]`; @c text is the C-safe `max__int`), what the
     * runtime, diagnostics and a print show. Display only (clone-ness is
     * @c mono_clone). A hoisted `@staticmethod` (@c static_of) has
     * `<Struct>.<name>`, an enum's `.of` / `.all` `<Enum>.of`, a minted mock
     * `Mock[P]`(`.calls`, `.returns`). NULL on an ordinary decl; owned by the
     * program. */
    const char *src_name;
    uint32_t src_name_len;

    /* Owned by the PROGRAM's @c owned pool, not by this node's parent — so the
     * parent's free SKIPS it and the pool frees it exactly once. Set on a
     * monomorphized clone, which lives in @c items (where the backends look)
     * while being owned by the program that synthesized it. */
    bool prog_owned;

    /* TASK_DECL only: a GENERATOR task (`-> yields T`). The declared return
     * annotation is still rewritten to `List[T]` by the parser (a collecting
     * use types as the list), but the body keeps its VELO_AST_YIELD nodes and
     * the decl carries this marker — slice 1 collects eagerly on both
     * backends; the PLANNED lazy slice keys the per-use-site driver split on
     * it. The element type is the annotation's single type argument.
     * Survives velo_ast_clone's whole-struct copy (monomorphization). */
    bool is_generator;

    /* TASK_DECL / STRUCT_DECL: the generic original a monomorphized clone
     * was made from (a generic task's or struct's clone, or a method of a
     * struct clone); NULL otherwise. Not owned: the original stays in the
     * program's pool after the mono pass drops it from @c items. */
    const struct velo_ast_node *mono_from;

    /* TASK_DECL, a generic generator's ORIGINAL: D10's answer
     * (tc_generic_gen_owns), memoized by the first check that asks. 0 = not
     * yet. velo_ast_clone does not copy it (it copies @c mono_from). */
    uint8_t gen_owns_stamp;
    /* TASK_DECL, a generic struct's ORIGINAL method: door D4's answer
     * (tc_generic_mut_below), memoized like @c gen_owns_stamp. */
    uint8_t mut_below_stamp;

    /* FOR / WHILE only: a `parallel for`/`parallel while`. Set by
     * the parser when the `parallel` soft keyword precedes the loop — an
     * orthogonal marker to @c flag (which means `coop` on a loop), and the two
     * are mutually exclusive by construction: parse_stmt consumes at most one
     * of `coop`/`parallel` before the loop. A parallel loop spawns one child
     * per iteration into an implicit Domain and joins at the end; its body is
     * restricted to SYNCHRONOUS constructs and may mutate only
     * what it creates inside itself (the no-copy tensor-builder rule). See
     * docs/parallel-for.md. */
    bool is_parallel;
    bool file_park_site; /**< a FILE PARK SITE (velo/lang/file_park_plan.h) */

    /* WHILE only: the loop the self-tail-call rewrite wrapped around a task's
     * body (typecheck_tailcall.c); its label is minted. Read by the compiler
     * queries. */
    bool tail_loop;

    /* TASK_DECL only: on a WORKER a front-end rewrite moved a task's body
     * into, the task it was moved out of (which now only calls it), and
     * which rewrite that was (a velo_ast_body_rewrite_t). The compiler
     * queries report a worker's calls and rewrites as that task's. Not
     * owned. */
    const struct velo_ast_node *body_of;
    uint8_t body_rewrite;

    /* TASK_DECL only: on a task the checker hoisted out of a struct as its
     * `@staticmethod` (typecheck_class.c), that STRUCT_DECL; its
     * @c src_name is `<Struct>.<name>`. The compiler queries report the task
     * as the struct's method, the debugger by @c src_name. Not owned. */
    const struct velo_ast_node *static_of;

    /* LET only: a temp that rewrite binds one argument of a self tail call
     * to (`<param>___I___t<n>`). The checker reports a type mismatch as the
     * call's argument, never by the minted name. */
    bool tail_arg;

    /* SPAWN, and every PARAM of the child it spawns: this edge was SYNTHESIZED
     * by the parallel-for desugar, so it passes the shared result
     * `Array[T]` buffer BY POINTER, uncopied — the no-copy tensor builder. The
     * shared buffer is safe HERE because children write disjoint slots and the
     * Domain drain is the join barrier, whereas an ordinary user spawn sharing
     * a mutable Array would race. See docs/parallel-for.md §10.3.
     *
     * ONE MARKER, BOTH ENDS OF ONE EDGE, and the second end became necessary
     * when the T3 crossing fence lifted: an ordinary spawned
     * `Array`/`Tensor` argument is now SNAPSHOTTED (the VM's spawn copy, the
     * C backend's ARG_COPY_ARRAY region copy), so "is this an Array argument"
     * stopped being able to tell the two apart. A reader at the SPAWN asks
     * spawn->pfor_spawn (typecheck_types_lookup.c's array_fence exception, the
     * C backend's spawn-arg gate, the VM through VELO_SPAWN_IS_PFOR); a reader
     * at the PARAM asks the param's (the C backend's param_arg_copy_kind, whose
     * answer decides the region field, the adopt and the destroy alike). Both
     * are the same statement about the same edge, which is why it is one flag
     * and not two that could disagree. */
    bool pfor_spawn;

    /* CALL only: a call of the chunk task an eligible comprehension was
     * rewritten into (docs/auto-parallel-design.md section 5.2,
     * typecheck_derive_par.c). Its arguments are the buffer, the chunk's
     * `lo` and `hi` (0 and the count), the range's start and step, then the
     * captures; both backends run it through velo_par_fill, which runs the
     * index range on several cores or calls the task once, inline. */
    bool par_fill;

    /* A SPAWN's ARGUMENT, DEC-1573-1 (b): a Socket struct field
     * (`spawn f(p.stdout) inside d`) the child BORROWS for its Domain block
     * instead of taking: the checker stamps it (mark_moved_spawn_args), the
     * VM's SPAWN (through its site row's borrow mask) and the native
     * spawn-arg emitter read it and leave the Socket in the spawner's pool,
     * and the placement pass pins the site (`arg-borrow`). */
    bool spawn_borrow;

    /* SPAWN only (docs/multicore-runtime-design.md §4.2): the
     * placement classification the checker's back pass stamps on every user
     * spawn site of a RECORDING check (typecheck_place.c
     * tc_mark_spawn_placement). `placement_checked` says the pass ran over
     * this node; `pin_reason` is then its velo_lang_pin_reason_t —
     * VELO_LANG_PIN_NONE for a REMOTE-SAFE site, else the rule that pins it.
     * velo_lang_spawn_placement (placement.h, the ONE predicate both backends
     * read) is what turns the pair into a verdict; a node the pass never saw
     * (a check without types — the test-only entry) is PINNED, the
     * conservative answer. Re-stamped by every recording check that
     * SUCCEEDS (the pass returns early on a failed check or one without
     * types, leaving the previous stamps — which only a backend run of a
     * program that passed could read). A `pfor_spawn` is remote-safe on
     * its own marker and needs neither. */
    bool placement_checked; /**< The placement pass ran over this SPAWN. */
    uint8_t pin_reason;     /**< A velo_lang_pin_reason_t; read only when
                               @c placement_checked, and a value past
                               VELO_LANG_PIN_REASON_COUNT reads as pinned. */
    /* THE EFFECT STAMP (docs/function-effects-design.md): on a LAMBDA and on
     * a TASK_DECL, the VELO_LANG_FX_* set its function type carries. The
     * checker types the value from this stamp; its back pass
     * (typecheck_effects.c tc_fx_settle) computes the exact set from the
     * recorded body. The stamps settle on throwaway COPIES of the program
     * before the real check runs (typecheck_impl), so the real check reads
     * exact ones. Only ever grows on one tree. */
    uint8_t fx_stamp;
    /* On a LAMBDA: its structural fingerprint, taken as the check reaches it
     * (before its body's rewrites), so a settling copy and the real check
     * key its effect seed alike (typecheck_effects.c tc_fx_shape_of). */
    uint32_t fx_shape;

    /* THE RECEIVE SUMMARY (typecheck_rx.c tc_mark_rx_summary, the
     * recording check's back pass; read at quiescence through
     * velo_chan_rx_held). On a `Chan()` mint CALL: @c rx_hold — the minting
     * task may itself take a call off this channel (directly or through a
     * synchronous call), or the program receives somewhere the summary
     * cannot track, so the channel is held for its whole life. On a
     * TASK_DECL: @c rx_params — bit k set when the task, directly or
     * through what it calls or spawns, may take a call off its k-th
     * parameter, a request channel; a spawn of it counts the child as a
     * live receiver of that argument until it ends. Re-stamped by every
     * recording check. */
    bool rx_hold;
    uint32_t rx_params; /* VELO_AST_RX_MAX_PARAMS bits */

    /* FOR / WHILE only (docs/parallel-for.md §10.1): the
     * RESULT-BINDING surface a `parallel` loop requires — `out [: T] =
     * parallel for i in xs: … <tail expr>`. @c result_name/@c
     * result_name_len are the borrowed target-name slice (like @c label,
     * never a binding of its own until the checker calls sym_define on it);
     * NULL/0 when the loop is the plain (non-`parallel`) form, OR the
     * checker-rejected BARE `parallel for` with no binding at all (the parser
     * still accepts that shape so the checker can give it a friendly
     * diagnostic instead of a parse error). @c result_type is the optional
     * `: T` annotation node (owned by this node — freed with it, like a
     * LET's own type slot) — NULL for an inferred result. */
    const char *result_name;
    uint32_t result_name_len;
    velo_ast_node_t *result_type;

    /* The declaration's docstring — its first body statement if that is a
     * string literal, lifted out of the body by the parser (so it never
     * executes) into this borrowed lexeme slice (quotes included). NULL when
     * there is none.
     *
     * Carried by every declaration that can be documented: a TASK_DECL (a task
     * or a struct method), a STRUCT_DECL, an ENUM_DECL, a PROTOCOL_DECL, a
     * SUM_DECL, a CONST_DECL, and the PROGRAM node (the module's own, at the
     * top of the file). How hard it is pressed for differs: the MODULE's is
     * mandatory (a load/check error), a task's or method's is a note, and every
     * TYPE declaration's is fully optional — a struct's fields, or an enum's
     * members, usually say it already.
     *
     * A one-line declaration (SUM_DECL, CONST_DECL) has no body to open with a
     * string, so its docstring is written in an indented block BELOW it
     * (parse_trailing_docstring); it lands in this same slot.
     *
     * ALWAYS TRIPLE-QUOTED: a plain `"…"` in a docstring position is a parse
     * error, so a consumer may rely on the lexeme opening with `"""` (the C
     * backend's comment reflow does). */
    const char *doc;
    uint32_t doc_len;

    /* PROGRAM only: the license expression of the source's own leading
     * `# SPDX-License-Identifier:` comment, or NULL. Borrowed like @c doc. The
     * C backend repeats it on line 1 of its output, so generated C carries the
     * license of the velo source it came from and never one of velo's own. */
    const char *spdx;
    uint32_t spdx_len;

    /* Source `#` comments the parser attached to this node (borrowed slices
     * into the token list's source, like @c text — freed with nothing). @c
     * lead_comment is the own-line run of comments immediately above the node
     * (one span, may include interior newlines); @c trail_comment is an inline
     * comment on the node's own line. NULL when absent. Consumed by the C
     * backend to fold comments into generated source. */
    const char *lead_comment;
    uint32_t lead_comment_len;
    const char *trail_comment;
    uint32_t trail_comment_len;

    /* TASK_DECL only: capability flags DERIVED from what the task body uses
     * (a bitset of @ref velo_task_flag) — e.g. `spawn` / `with Domain()` sets
     * SPAWNS_TASKS|MESSAGING. 0 if the task uses none. The one rule is
     * velo_ast_task_flags_of: the parser stamps it, the checker re-stamps it
     * on the final tree. */
    uint32_t task_flags;

    /* TASK_DECL only, set by the module loader when merging imported modules:
     * the origin module's docstring lexeme, so the task inherits ITS module's
     * provenance tags (not the merged program's). NULL => inherit from the
     * program's own module docstring (the single-file / main-module case). */
    const char *mod_doc;
    uint32_t mod_doc_len;

    /* TASK_DECL only, set by the module loader alongside @c mod_doc: the origin
     * module's `@deprecated` message (velo/lang/meta.h) — a deprecated module
     * deprecates the tasks it exports, so they say so in their own
     * velo_task_info_t. NULL when that module is NOT deprecated; a non-NULL
     * EMPTY slice for a bare `@deprecated` (deprecated, no message).
     *
     * Read it only when @c mod_doc is non-NULL — that, not this, is what marks
     * the task as imported. For a task of the MAIN module both are NULL and the
     * module's deprecation is read from the program node's own attributes. */
    const char *mod_dep;
    uint32_t mod_dep_len;

    /* FOR/WHILE only: the loop's OPTIONAL label, `for x in xs as
     * name:` / `while cond as name:` — a borrowed slice into the token
     * source, like @c text, and NULL when the loop is unlabeled (no `as`
     * clause was written). This is a NEW field rather than the wrapper node
     * (`VELO_AST_LABELED_LOOP`) an earlier design considered: FOR/WHILE
     * together are read by ~90 kind-switch call sites across the checker and
     * both backends (VELO_AST_FOR/VELO_AST_WHILE each appear in 47 of them,
     * counted at the field's introduction), and a wrapper kind would need an
     * explicit arm — recurse into the wrapped loop, or decline — at every one
     * that switches on @c kind, several with a `default:` that would
     * otherwise silently mis-classify an unrecognized wrapper (e.g.
     * a loop-control predicate falling through to its default arm).
     * A same-purpose field on the existing kind changes none of them: every
     * reader that does not care about labels keeps not caring, exactly as it
     * already ignores fields like @c task_flags on a non-TASK_DECL node.
     * Never a binding — a label is not a value (see docs/lang/naming.md
     * R15) — so it has no symbol-table entry and cannot collide with a
     * same-named variable. */
    const char *label;
    uint32_t label_len;

    velo_ast_list_t items; /**< Variable-arity children (see kind). */

    /* The `@name` / `@name[args]` DECORATOR attributes written above this node,
     * in source order (each a VELO_AST_META node with @c flag false). Two
     * positions carry them: a TASK_DECL (attributes above the task), and the
     * PROGRAM node itself — the MODULE's own, written above its docstring,
     * which is the boundary between "about the module" and "about the next
     * declaration". Empty otherwise.
     *
     * Kept out of @c items so every existing consumer that walks a task's
     * params/body is unaffected by an attribute — only the meta layer
     * (velo/lang/meta.h) reads these.
     *
     * OWNED (freed with the node), EXCEPT on the merged PROGRAM the module
     * loader builds: that node BORROWS the main module's list, and is freed
     * shallowly by velo_lang_loaded_free — never hand it to velo_ast_free. */
    velo_ast_list_t metas;

    /* The type arguments the source still writes: on a retargeted annotation
     * and a checked constructor CALL `Box[int](3)` (velo_ast_clone copies
     * them). BORROWED from the program's pool: a free touches the array. */
    velo_ast_list_t spelled_args;

    /* PROGRAM only: the module's `@name(args)` ACTION attributes (each a
     * VELO_AST_META node with @c flag true), in source order — the `@` forms
     * that decorate nothing and fire where they are written (`@compile_error`).
     *
     * Deliberately NOT in @c items, which holds the module's DECLARATIONS: an
     * action lowers to no code, so a META node among the declarations would
     * have to be skipped by every top-level walk in the checker and in BOTH
     * backends, and the one that forgot would walk into it with uninitialised
     * state. The list keeps the actions' own source order, which is all their
     * semantics needs.
     *
     * OWNED (freed with the node). The loader's merged PROGRAM leaves it EMPTY:
     * each file's actions fire as that file is READ (velo_lang_meta_actions),
     * which is also why they need not survive the merge. */
    velo_ast_list_t actions;

    /* f-string desugaring sub-lexes each `f"…"` into `("…" + str(expr) + …)`;
     * the resulting sub-token-lists are owned here (PROGRAM node only) because
     * the desugared subtree borrows their source. Freed with the node, after
     * its children. */
    struct velo_token_list *aux_tokens;
    size_t naux_tokens;

    /* PROGRAM only: lexemes the META LAYER SYNTHESIZED, which exist in no
     * source file — a `@typename(x)` expands into a STRING node whose text is
     * the type's name, and @c text is a BORROWED slice everywhere else. They
     * are owned here for the same reason @c aux_tokens is: the node that
     * borrows one outlives the expansion that made it.
     *
     * Intern with @ref velo_ast_own_text. */
    char **owned_texts;
    size_t nowned_texts;
    size_t owned_texts_cap;

    /* PROGRAM only: each module's SOURCE PATH, indexed by the @c mod_id every
     * declaration carries. Stamped by the LOADER when it merges; NULL for a
     * program the loader never made, whose declarations are all module 0.
     *
     * IT RIDES THE PROGRAM NODE for the same reason @c mod_id and the IMPORT
     * nodes do: the backends re-check with only the PROGRAM
     * (@ref velo_lang_run_vm / @ref velo_lang_codegen_c are self-sufficient by
     * contract), so a side table held by the loader could never reach them,
     * and a diagnostic raised during one of those re-checks would name the
     * wrong file.
     *
     * BORROWED, both the array and the strings — the loader owns them, and
     * @ref velo_lang_loaded_t already requires its internals to outlive the
     * merged program. A diagnostic COPIES the path when it is added
     * (@ref velo_lang_diag_add_in), so it may outlive both.
     *
     * Index 0 is the main file and is deliberately unused by the reporter: the
     * caller already passes that path to @ref velo_lang_diag_report, so a
     * single-file program's diagnostics are unchanged. */
    const char *const *mod_paths;
    size_t nmod_paths;

    /* PROGRAM only: the entry module's own name when it is built as a
     * LIBRARY or MODULE unit (`--emit-lib` / `--emit-module`: the file's
     * stem), which a bare `__name__` in module 0 then folds to; NULL for an
     * entry program, whose `__name__` is `"__main__"`. Stamped by the driver
     * after the load and before the first check; it rides the PROGRAM node for
     * the reason @c mod_paths does. Owned by this PROGRAM's
     * @c owned_texts pool (intern with @ref velo_ast_own_text). */
    const char *unit_name;

    /* PROGRAM only: every node the PROGRAM ITSELF owns and frees. Two kinds
     * land here, and they differ in whether they are still in the tree:
     *
     *   - subtrees the META LAYER EXPANDED AWAY (a dead `@if` arm, the argument
     *     of a folded `@typename`). OUT of the tree, and deliberately NOT freed
     *     on the spot: a pass may still hold a pointer INTO one (the deferred
     *     operator checks record an expression node and read it back after the
     *     walk), so freeing one is a use-after-free that fires only on a
     *     program that ALSO has a type error.
     *   - MONOMORPHIZED CLONES of a generic task, one per instantiation. These
     *     ARE in the tree — ordinary concrete declarations, sitting in @c items
     *     where every backend already looks — and they carry @c prog_owned, so
     *     their parent's free skips them and this pool frees them exactly once.
     *
     * Hand a node over with @ref velo_ast_own. */
    velo_ast_list_t owned;

    /* PROGRAM only: the struct layouts a folded `@sizeof` COMMITTED TO.
     *
     * `@sizeof(Point)` is folded in the FRONT END into an int literal, so both
     * backends see the same number and cannot disagree — but the number comes
     * from the checker's MODEL of what the C backend emits, while the real
     * sizes belong to whichever C compiler compiles that C. This is the model's
     * receipt: one entry per struct a `@sizeof` answered for, which the C
     * backend turns into a `_Static_assert`. A target where the model is wrong
     * then FAILS TO COMPILE instead of silently carrying a wrong number.
     *
     * Two decl kinds are pinned, and they are exactly the two whose width the
     * checker GUESSES: a STRUCT_DECL (a modelled field layout) and an ENUM_DECL
     * (C leaves an enumerated type's width implementation-defined). The other
     * scalars need no receipt — their size is fixed by the type the backend
     * spells, `int64_t` / `double` / `bool`.
     *
     * Add with @ref velo_ast_add_size_pin; freed with the expansion pools. */
    struct velo_ast_size_pin {
        /** The STRUCT_DECL or ENUM_DECL asked about. */
        const struct velo_ast_node *decl;
        int64_t bytes; /**< What the fold answered. */
    } *size_pins;
    size_t nsize_pins;
    size_t size_pins_cap;

    /* PROGRAM only: the `struct velo_macro_expansion` frames every `@macro`
     * invocation mints, one per expansion, individually
     * malloc'd so a tagged node's @c expanded_from stays a stable pointer
     * across this pool's own growth.
     *
     * OWNED HERE, NOT BY ANY ONE TYPECHECK CALL: the sanctioned pattern
     * (every codegen-parity case) re-checks the same program node twice —
     * `velo_lang_run_vm` then `velo_lang_codegen_c`, both self-sufficient by
     * contract — and the second check's own diagnostics may read
     * `expanded_from` on a node the FIRST check tagged. A pool scoped to one
     * typecheck call and freed at ITS end is a use-after-free waiting to fire
     * on exactly that path (measured: ASan on a macro whose body triggers a
     * lint on a second check). Rooting the pool on the PROGRAM instead makes
     * its lifetime the AST's, exactly like @c owned_texts / @c size_pins
     * above — and by the same construction that makes recording a decl's size
     * twice a no-op (@ref velo_ast_add_size_pin), no macro invocation is
     * expanded twice: the CALL node macro_expand/macro_expand_procedural
     * consumed is gone from the tree, so a later check cannot re-expand it:
     * so this pool only ever grows, never duplicates an entry for the same
     * invocation.
     *
     * Opaque like @c expanded_from itself: this array only ever stores and
     * frees the pointer (@ref velo_ast_pool_macro_frame /
     * @ref velo_ast_free_expansions), never dereferences a frame's fields —
     * those belong to typecheck.c alone. */
    const struct velo_macro_expansion **frame_pool;
    size_t nframe_pool;
    size_t frame_pool_cap;
};

/**
 * @brief Does IDENT @p n read the PAYLOAD of a `T | None` local the checker
 *        proved present (docs/optional-design.md DEC-OPT-7)?
 *
 * The node is typed T while its local is the optional, so a backend unwraps
 * here and never re-derives the narrowing. Readers: the C backend's IDENT
 * lowering (codegen_expr.c lower_expr_ident, `.velo__value`; a pointer
 * payload's read is the pointer itself, NULL being None) and its
 * binding identity (codegen_types_frame.c cg_ident_identity). The VM needs
 * no read: its load NARROWs a cell row read at a bare kind
 * (compiler_locals.c emit_load_as).
 */
static inline bool
velo_ast_read_unwraps(const velo_ast_node_t *n)
{
    return n != NULL && n->unwraps_optional;
}

/**
 * @brief Is @p pat, a match arm's top-level pattern over a `T | None`
 *        subject, tested against the PAYLOAD of a present subject
 *        (docs/optional-design.md DEC-OPT-9)?
 *
 * The checker stamps it on every arm but a `case None:`, a `_` and a capture
 * of the whole optional; the arm matches only when the subject is present,
 * and then its pattern (a capture binding T, a literal, a sequence ...) is
 * tested against the payload. Readers: the VM's compile_opt_arm_test
 * (compiler_stmt.c), the C backend's sync arm (codegen_stmt_match.c
 * lower_opt_match_arm), goto-form arm (codegen_async_branch.c
 * emit_goto_match_arm_test) and cg_opt_arm_takes_whole (codegen_optional.c),
 * which the match gates read (codegen_gate_stmt.c MATCH arm,
 * codegen_gate_park.c cg_goto_match_arm_ok).
 */
static inline bool
velo_ast_pattern_unwraps(const velo_ast_node_t *pat)
{
    return pat != NULL && pat->kind == VELO_AST_PATTERN &&
           pat->unwraps_optional;
}

/**
 * @brief Is @p pat the literal pattern `None` (`case None:`)?
 *
 * Over a `T | None` subject it matches an absent subject; the backends test
 * presence for it instead of comparing a payload.
 */
static inline bool
velo_ast_pattern_is_none(const velo_ast_node_t *pat)
{
    return pat != NULL && pat->kind == VELO_AST_PATTERN &&
           pat->aux == VELO_AST_PAT_LITERAL && pat->a != NULL &&
           pat->a->kind == VELO_AST_NONE;
}

/**
 * @brief The RECEIVER of a tensor-view builtin call — the `t` in
 *        `t.reshape[2, 3]()`, `t.transpose()`, `t.slice[1, 3]()`.
 *
 * THE SHAPE OF THESE CALLS IS SPELLED ONCE, HERE, and both backends read it
 * through these two accessors rather than each walking `n->a->a->a`. A view is
 * a method rather than a free function (a free `reshape` would reserve an
 * ordinary lowercase name in global scope), so its callee is an ATTR — or, when
 * the operation takes compile-time arguments, an INDEX over that ATTR — and
 * that is two node kinds' worth of pointer-chasing that three consumers would
 * otherwise each rederive. `velo_ast_call_kind_t`'s TENSOR_* rows name this
 * pair for exactly that reason.
 *
 * Out of line rather than `static inline`: these are compile-time AST walks
 * run once per call node, no emitted C includes this header, and ast.c already
 * owns the rest of the node vocabulary — so there is no header-only necessity
 * the way there is for the `cg*.h` / `dtype.h` leaves.
 *
 * @param call A CALL node whose recorded kind is one of the TENSOR_* views.
 */
const velo_ast_node_t *velo_ast_view_recv(const velo_ast_node_t *call);

/**
 * @brief Bracket argument @p k of a tensor-view builtin call (`t.slice[1, 3]()`
 *        -> 1 and 3), in written order, or NULL when the view takes none, or
 *        @p k is past the bracket's actual arity (`t.slice`'s
 *        optional third `step` arg reads index 2 this way, rather than every
 *        caller re-deriving the bracket's own arity first).
 *
 * The bracket is an ordinary `VELO_AST_INDEX`, so argument 0 is `b` and the
 * rest ride `items` — T1's widening, and the same layout a multi-index
 * subscript uses.
 */
const velo_ast_node_t *velo_ast_view_arg(const velo_ast_node_t *call, size_t k);

/**
 * @brief Does this `VELO_AST_INDEX` subscript name a RANK-REDUCING VIEW of its
 *        Array/Tensor base (`t[i]` on a rank-2 tensor) rather than one element
 *        (classifier slice C6)?
 *
 * A NAMED PREDICATE (CLAUDE.md's rule) read at TWO sites, so a third cannot
 * drift from them: the VM compiler's INDEX arm (`compiler.c`, which emits
 * @c VELO_OP_TENSOR_ROW instead of an element read) and the native EMITTER
 * (`codegen.c`, which emits @c velo_cgarray_row instead of the dtype
 * accessor). Two neighbours deliberately do NOT call it: the native gate's
 * ARRAY arm (`codegen_gate.c`) gates the index EXPRESSIONS identically
 * whether the subscript is a view or an element and relies on the checker's
 * recorded result type — the same fact this predicate reads — so nothing
 * branches there; and the fault-latch test (`node_has_fallible`) treats every
 * @c VELO_AST_INDEX as fallible unconditionally. A gate that admitted what
 * the emitter lowered as an
 * element is exactly the drift the fence lift measured: seven probe programs
 * emitted `velo_cgarray_get_f64(...)` into a `velo_cgarray *` binding and the
 * generated C stopped compiling.
 *
 * IT READS THE CHECKER'S DECISION rather than recomputing the arity/rank
 * comparison: the subscript is a view exactly when its own recorded result
 * type is an ARRAY while its base's is too. There is therefore no second copy
 * of the rank rule for a backend to disagree with — which is the same reason
 * @ref velo_ast_fuse_node_ok keys on a node's recorded type.
 *
 * False for every non-INDEX node, for a base that is not an array, and on any
 * node the checker did not type.
 */
bool velo_ast_tensor_index_is_view(const velo_ast_node_t *n);

/**
 * @brief Does this `VELO_AST_SLICE` name a run-time ROW RANGE of an
 *        Array/Tensor — `t[lo:hi]`, `t.slice[lo, hi]()`'s run-time twin
 *        (classifier slice C6)?
 *
 * The companion NAMED PREDICATE to @ref velo_ast_tensor_index_is_view, read at
 * the same four kinds of site: `compiler.c`'s SLICE arm, `codegen_gate.c`'s,
 * `codegen_expr_aggregate.c`'s, and `node_has_fallible` (`codegen_feature.c`) —
 * the last because a tensor row range FAULTS on a bad range while a step-less
 * string/list slice is clamped and never does, so the two cannot share the
 * latch decision. The checker's frozen walks read it too (expr_frozen,
 * share_walk, tc_chain_link): the range is a VIEW, so it inherits its base's
 * mutability.
 *
 * Keyed on the BASE's recorded type, since a row range is the only thing a
 * SLICE of an array can be (the checker refuses an omitted bound and a step by
 * name).
 */
bool velo_ast_tensor_slice_is_rows(const velo_ast_node_t *n);

/**
 * @brief Does @p call's callee literally SPELL one of the tensor KERNEL
 *        names (`matmul`/`matmul_accel`/`relu`/`sum`), as an ATTR?
 *
 * A NAMED PREDICATE (CLAUDE.md's rule) reused at every site that must not
 * trust a CALL node's `aux` as a tensor call kind on faith alone: `aux` is
 * OVERLOADED between `velo_ast_call_kind_t` and an ORDINARY struct method
 * call's declaration-order receiver index (`typecheck_call.c`'s
 * `annotate(node, si)`), and a struct count past 40 — routine once a program
 * imports `ast`, whose curated structs alone reach it — can put the latter
 * numerically inside the former's small range (measured: `_Lexer._at_end()`
 * landed on `si == 44 == VELO_AST_CALL_BUILTIN_TENSOR_MATMUL`). This predicate
 * is necessary but NOT sufficient on its own: a real ordinary method NAMED
 * `sum`/`slice`/etc. on a struct whose OWN index also collides needs the
 * RECEIVER'S TYPE checked too (each caller's own type system — `rtype->kind
 * == VELO_LT_ARRAY` on the VM side, `ctype_of(...) == CT_ARRAY` on the
 * native side — so this predicate does not attempt it, and stays
 * type-system-agnostic, out of line, and shared by both). Every call site
 * that reads a tensor `aux` value MUST pair this with that type check.
 *
 * Safe on any CALL node: false whenever the callee is not an ATTR, so a
 * bare function/method call of any other shape never matches.
 */
bool velo_ast_call_names_tensor_kernel(const velo_ast_node_t *call);

/**
 * @brief The value of @p call's keyword argument @p name, or NULL when the
 *        call has none: the one reading of a kernel's keyword operands, so
 *        the checker, the VM compiler and the C emitter agree about which
 *        argument is which.
 */
const velo_ast_node_t *velo_ast_call_kwarg(const velo_ast_node_t *call,
                                           const char *name);

/**
 * @brief Is @p call `a.to_le_bytes()`, `Array[fmt].from_le_bytes(b)` or
 *        `fs.read_into(f, pos, a)` as the checker recorded it?
 *
 * Each tests the recorded call kind AND the callee's shape (`aux` is shared
 * with a struct method's receiver index, see
 * @ref velo_ast_call_names_tensor_kernel), so a struct method of the same
 * name never matches. Read by the VM compiler, the C gate and the C emitter
 * alike, so the three admit exactly the same calls.
 */
bool velo_ast_call_is_to_le_bytes(const velo_ast_node_t *call);
/** @copydoc velo_ast_call_is_to_le_bytes */
bool velo_ast_call_is_from_le_bytes(const velo_ast_node_t *call);
/** @copydoc velo_ast_call_is_to_le_bytes */
bool velo_ast_call_is_fs_read_into(const velo_ast_node_t *call);

/**
 * @brief Does @p call's callee literally SPELL one of the tensor VIEW names
 *        (`reshape`/`transpose`/`slice`), as a plain ATTR (`t.transpose()`)
 *        or an INDEX over one (`t.reshape[2,3]()`/`t.slice[1,3]()`)?
 *
 * @ref velo_ast_call_names_tensor_kernel's own doc has the full aux-overload
 * finding this predicate defends against identically; combine it with a
 * receiver-type check the same way.
 */
bool velo_ast_call_names_tensor_view(const velo_ast_node_t *call);

/**
 * @brief Which elementwise tensor kernel @p op selects — a @ref
 *        velo_tensor_op_t value, or -1 when @p op is not one of `+ - * / ** //
 * %`. Only the first four fuse (@ref velo_ast_fuse_node_ok).
 *
 * THE ONE MAPPING from a token to a kernel, because THREE places select on it
 * and two of them are different backends: the VM compiler's binary arm (which
 * packs the answer into `VELO_OP_TENSOR_BINOP`'s operand), the native gate, and
 * the native emitter (which names the scalar rule the FUSED loop inlines). Two
 * of those three deciding `+` differently would be a silent wrong answer on one
 * backend, which is this project's costliest defect class.
 *
 * Returned as `int` rather than the enum so that ast.h — a header fifteen
 * files include — does not have to pull in `tensorkern.h`; ast.c holds the one
 * definition and the one include.
 */
int velo_ast_tensor_binop(velo_token_kind_t op);

/** Upper bound on a fused elementwise-chain statement's distinct tensor
 * leaves. Both backends' fusion detection caps at
 * this; a chain with more leaves simply does not fuse, which is always a
 * legal answer. An ALIAS for @ref VELO_FUSE_MAX_LEAVES (fuse.h) rather than a
 * second definition — this file's own spelling for its own callers
 * (`velo_ast_fuse_node_ok`/`_collect_leaves` below, and codegen_stmt_fuse.c),
 * which need no other part of fuse.h. */
#define VELO_AST_FUSE_MAX_LEAVES VELO_FUSE_MAX_LEAVES

/**
 * @brief Is @p n an ELEMENTWISE tensor expression a fusion pass can inline,
 *        and how deep?
 *
 * THE ONE DETECTION, shared by the VM compiler (compiler.c's
 * `compile_fused_bind`) and the C backend's automatic fusion
 * (codegen_stmt_fuse.c's `lower_fused_bind`) — a chain either backend fuses and
 * the other does not would be a silent rounding divergence, this project's
 * costliest defect class (see @ref velo_fuse_recipe_t, fuse.h). Extracted from
 * the C backend's original (native-only) `fuse_node_ok` unchanged in every
 * observable way: `n->rtype->kind == VELO_LT_ARRAY` reads the same answer as
 * codegen's own `ctype_of(n) == CT_ARRAY` at every reachable call site (both
 * only ever run on a fully checked, monomorphized tree — the one case where
 * they could differ, a symbolic dimension variable, cannot reach a fusion
 * decision on either backend, each already refusing it elsewhere).
 *
 * A TENSOR LEAF is a bare native IDENT of array type — deliberately nothing
 * else, because a fused loop re-reads a leaf several times and a name is the
 * one tensor expression that can be re-read for free and with no side effect.
 * Anything richer (a view, a call, a matmul) is a leaf this pass refuses, so
 * the whole statement takes the ordinary (unfused) path — never a wrong
 * answer, only a missed fusion.
 *
 * A SCALAR LEAF is the same rule for the broadcast operand: a
 * bare IDENT or an `int`/`float` LITERAL, never a compound scalar expression.
 * `w - lr * g` and `t * 2.0 + 1.0` therefore fuse; `t * (lr * 2.0)` does not,
 * because its inner node is a scalar BINARY rather than a leaf — the
 * missed-fusion answer, which is always legal. A scalar leaf is admitted ONLY
 * as an operand of an array-typed binary node, so the chain's ROOT is always a
 * tensor and every accepted tree has at least one tensor leaf.
 *
 * @ref velo_ast_fuse_scalar_leaf_ok is the named predicate for that second
 * rule; it is read HERE and by @ref velo_ast_fuse_collect_scalars, which must
 * agree about what a scalar leaf is or the two backends would push a different
 * number of operands than they read.
 *
 * @param depth receives the operator depth (0 for a leaf); the caller
 *              requires at least ONE intermediate (depth >= 2) — a single
 *              `a + b` is already one loop inside the kernel, so fusing it
 *              would add a runtime guard and a fallback arm to buy nothing.
 */
bool velo_ast_fuse_node_ok(const velo_ast_node_t *n, int *depth);

/**
 * @brief Is @p n a SCALAR LEAF of a fusable chain — a bare IDENT or an
 *        `int`/`float` literal of scalar (non-array) numeric type?
 *
 * ONE COPY of the rule, read by @ref velo_ast_fuse_node_ok (which decides
 * whether the chain fuses at all) and by @ref velo_ast_fuse_collect_scalars
 * (which decides how many operands the VM pushes and the recipe reads). Two
 * inline copies on two different axes is the defect shape CLAUDE.md names; here
 * a drifted copy would be an operand-count mismatch between the compiler and
 * the evaluator, i.e. a stack read of the wrong slot.
 *
 * The literal kinds are admitted because a literal re-reads for free exactly as
 * a name does — the property the tensor-leaf rule is about — and `t * 2.0` is
 * the commonest broadcast a program writes.
 */
bool velo_ast_fuse_scalar_leaf_ok(const velo_ast_node_t *n);

/**
 * @brief Collects @p n's distinct TENSOR leaf names into @p out (deduped by
 *        lexeme, so `a * a` reads one leaf), in the same order @ref
 *        velo_ast_fuse_node_ok's own left-to-right recursion visits them.
 *
 * SCALAR leaves are skipped here and collected by @ref
 * velo_ast_fuse_collect_scalars instead: the two operand kinds are counted
 * separately because only the tensor ones take part in the run-time fusion
 * CONDITION (contiguity and shape agreement are questions about a block).
 *
 * @p n must already be one @ref velo_ast_fuse_node_ok accepted. Answers false
 * when there are more than @ref VELO_AST_FUSE_MAX_LEAVES distinct leaves —
 * always a legal "does not fuse" answer, never a wrong one.
 */
bool velo_ast_fuse_collect_leaves(const velo_ast_node_t *n,
                                  const velo_ast_node_t **out, size_t *count);

/**
 * @brief Collects @p n's SCALAR leaves into @p out, in the same left-to-right
 *        order, with NO dedup.
 *
 * Not deduped, deliberately: a scalar leaf is identified by NODE IDENTITY (a
 * pointer) rather than by lexeme, so two `1.0` literals are two operands and
 * there is no question of whether two spellings of the same value are the same
 * operand. That makes the compiler's index lookup exact instead of
 * lexeme-approximate, and costs one stack slot in a case nobody writes.
 *
 * @p n must already be one @ref velo_ast_fuse_node_ok accepted. Answers false
 * above @ref VELO_AST_FUSE_MAX_LEAVES — the legal "does not fuse" answer.
 */
bool velo_ast_fuse_collect_scalars(const velo_ast_node_t *n,
                                   const velo_ast_node_t **out, size_t *count);

/**
 * @brief Collect the left spine of a flat operator chain.
 *
 * A chain `a + b + c + ...` is a BINARY node whose `a` is a BINARY node, as
 * deep as the chain is long, so a walk that recurses into `a` costs a C-stack
 * frame a term. This is the one way a walk gets at the spine without that:
 * @p out receives a malloc'd array of the consecutive BINARY nodes from
 * @p top down (`(*out)[0] == top`, `(*out)[i + 1] == (*out)[i]->a`), @p n
 * their count, and the caller walks the array bottom-up (or top-down) in a
 * loop and frees it. The node under the last element (`(*out)[n - 1]->a`) is
 * not a BINARY node.
 *
 * @param top  The first node; any kind (a non-BINARY node yields n == 0).
 * @param out  Receives the array (NULL when n == 0 or on failure).
 * @param n    Receives the count.
 * @return false on allocation failure (nothing is returned), true otherwise.
 */
bool velo_ast_spine_collect(const velo_ast_node_t *top,
                            const velo_ast_node_t ***out, size_t *n);

/** How `==` / `!=` compares two values of one sum type. */
typedef enum velo_ast_sum_eq {
    /** No variant declares `__eq__`: reference identity, as for a struct
     *  without one. */
    VELO_AST_SUM_EQ_IDENTITY = 0,
    /** Every variant declares `__eq__` (hand-written or `@derive[eq]`):
     *  the same variant compares by its `__eq__`, two variants are unequal,
     *  None equals only None. */
    VELO_AST_SUM_EQ_STRUCTURAL = 1,
    /** Some variants declare it and some do not: the checker refuses `==`. */
    VELO_AST_SUM_EQ_MIXED = 2,
} velo_ast_sum_eq_t;

/**
 * @brief The `==` form of the SUM_DECL @p sum: THE one rule the checker (which
 *        refuses MIXED), the VM compiler and the C backend's gate and emitter
 *        read. Reads each variant's checker stamp (named_decl, or a minted
 *        error sum's resolved_decl), so it is asked only after a check.
 */
velo_ast_sum_eq_t velo_ast_sum_eq_form(const velo_ast_node_t *sum);

/**
 * @brief The SUM_DECL whose STRUCTURAL `==` compares operands of the
 *        (resolved) types @p a and @p b, or NULL: both that one sum, or the
 *        sum and one of its variant structs (either side, widened to the
 *        sum), and the sum's form VELO_AST_SUM_EQ_STRUCTURAL. Each backend
 *        passes the operand types its own type-variable resolution gives.
 */
const velo_ast_node_t *velo_ast_sum_eq_pair(const struct velo_lang_type *a,
                                            const struct velo_lang_type *b);

/**
 * @brief Does a dunder-call chain start at @p n: a dunder call whose receiver
 *        is a dunder call? The test both the checker and the VM compiler make
 *        before walking the chain with velo_ast_dunder_chain_collect.
 */
bool velo_ast_is_dunder_chain(const velo_ast_node_t *n);

/**
 * @brief The dunder-call twin of velo_ast_spine_collect, for a walk that
 *        must not recurse down a rewritten operator chain: @p out receives a
 *        malloc'd array of the consecutive dunder calls from @p top down
 *        (`(*out)[0] == top`, `(*out)[i + 1] == (*out)[i]->a->a`), @p n their
 *        count. The receiver of the last (`(*out)[n - 1]->a->a`) is not a
 *        dunder call.
 * @return false on allocation failure (nothing is returned), true otherwise.
 */
bool velo_ast_dunder_chain_collect(const velo_ast_node_t *top,
                                   const velo_ast_node_t ***out, size_t *n);

/**
 * @brief Does @p node's subtree hold a `spawn` whose call passes the bare
 *        identifier @p name (positionally or by keyword)? The ONE walk behind
 *        the checker's sync-call handle-move rule (tc_check_sync_handle_moves)
 *        and the native backend's NO_FURTHER_SPAWN backstop. Iterative (no
 *        recursion depth); true when it cannot allocate (the conservative
 *        answer). A renamed alias is not tracked.
 */
bool velo_ast_spawns_with_bare_name(const velo_ast_node_t *node,
                                    const char *name, uint32_t len);

/** @brief True when @p n is the top of a flat operator chain: a BINARY node
 *         whose `a` is a BINARY node. */
static inline bool
velo_ast_is_chain(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_BINARY && n->a != NULL &&
           n->a->kind == VELO_AST_BINARY;
}

/**
 * @brief The children of a flat operator chain, in the order a generic
 *        recursive walk visits them.
 *
 * For a walker whose arm for BINARY is "visit `a`, `b`, `c`, then `items`" with
 * no action on the BINARY nodes themselves: the leftmost operand, then each
 * spine node's `b`, `c` and items from the bottom of the spine up -- exactly
 * the sequence the recursion would visit, with the spine's own `a` links
 * (which are the BINARY nodes themselves) left out. A NULL child is kept (the
 * generic walkers all tolerate one). The walker loops over @p kids instead of
 * recursing down the spine, then frees the array. @p top must satisfy
 * velo_ast_is_chain().
 *
 * @return false on allocation failure (nothing is returned).
 */
bool velo_ast_chain_children(const velo_ast_node_t *top,
                             const velo_ast_node_t ***kids, size_t *nkids);

/**
 * @brief Frees @p node and every child it owns. NULL-safe. A flat operator
 *        chain is freed in a loop, so any depth is fine.
 */
void velo_ast_free(velo_ast_node_t *node);

/**
 * @brief Intern a SYNTHESIZED lexeme on @p program's owned-text pool.
 *
 * For the meta layer's expansions, whose text exists in no source file (a
 * `@typename(x)` becomes a STRING node reading `"int"`). Everywhere else a
 * node's @c text borrows the token list's source copy; these are owned by the
 * PROGRAM instead, so they outlive the expansion exactly as the borrowed ones
 * outlive the parse.
 *
 * @param program The PROGRAM node (the one being checked — on a multi-file
 *                program, the loader's merged node).
 * @param text    Copied; @p len bytes, not required to be NUL-terminated.
 * @return The interned lexeme (borrow it; the program frees it), or NULL on
 *         allocation failure.
 */
const char *velo_ast_own_text(velo_ast_node_t *program, const char *text,
                              size_t len);
/* @p sd's name as output shows it: its @c src_name when minted, else its
 * text; @p len gets the length. */
const char *velo_ast_struct_shown_name(const velo_ast_node_t *sd,
                                       uint32_t *len);
/* @p sd's name in a crossing refusal note (crossnote.h, whose names fit 8
 * bytes): its shown name when that fits, else its base name (`Pair` for
 * `Pair[int, str]`), never a cut-off instance. @p len gets the length. */
const char *velo_ast_struct_note_name(const velo_ast_node_t *sd, uint32_t *len);

/**
 * @brief Pin @p callee (an IDENT) as the BUILTIN of its name.
 *
 * Every front-end rewrite that synthesises a call to a builtin by name (the
 * f-string desugar's `str`/`format`, print's `str(enum)` wrap, `with`'s
 * `close`, the @derive bodies) marks the callee here, and the checker then
 * skips every user-name lookup for it, so a local / parameter / task / struct
 * of the same name cannot capture the call. The pin lives in the IDENT's
 * @c flag (otherwise unused on an IDENT).
 */
void velo_ast_pin_builtin_callee(velo_ast_node_t *callee);

/** @brief True when @p callee is an IDENT pinned by
 *  @ref velo_ast_pin_builtin_callee. */
bool velo_ast_callee_is_pinned_builtin(const velo_ast_node_t *callee);

/** @brief The loop the self-tail-call rewrite wrapped around @p task's body
 *  (its WHILE with @c tail_loop, the body's last statement, after the
 *  locals it keeps `str` / `bytes` parameters in), or NULL when nothing was
 *  rewritten. */
const velo_ast_node_t *velo_ast_tail_loop(const velo_ast_node_t *task);

/** @brief The worker a front-end rewrite moved @p task's body into (its
 *  @c body_of is @p task), read off the checked call that is now the task's
 *  whole body; NULL when the task was not rewritten. */
const velo_ast_node_t *velo_ast_body_worker(const velo_ast_node_t *task);

/** @brief The decl whose body runs for @p task: @p task, or the last worker
 *  of its chain of rewrites (@ref velo_ast_body_worker). */
const velo_ast_node_t *velo_ast_running_body(const velo_ast_node_t *task);

/** @brief The task as the source wrote it: @p decl itself, or for a worker
 *  (@c body_of), the task its body was moved out of, however many rewrites
 *  away. */
const velo_ast_node_t *velo_ast_source_task(const velo_ast_node_t *decl);

/** @brief True when @p n is a `continue` of @p loop that stands for a
 *  rewritten self tail call (it carries the call's position). */
bool velo_ast_is_tail_call_site(const velo_ast_node_t *loop,
                                const velo_ast_node_t *n);

/**
 * @brief Does @p call's @c aux hold a velo_ast_call_kind_t: is its callee an
 *        IDENT, a TYPE or a module-dotted ATTR?
 *
 * A METHOD call (any other ATTR callee) reuses @c aux for its receiver's
 * struct index, which can equal any call kind by value, so a reader asks this
 * before switching on the kind. Read by cc_shared_call (the VM),
 * node_is_served_op (the C backend), the TXN-PURE and waits walks
 * (typecheck_defer.c), the escape analysis (escape.c, escape_carry.c), the
 * read-only transaction rules (typecheck_dunder.c), the reach walk
 * (typecheck_reach.c) and the uses query (uses.c).
 */
bool velo_ast_call_kind_applies(const velo_ast_node_t *call);

/**
 * @brief Is @p call `o.f(x)` through a FUNCTION-TYPED FIELD `f`, rather than
 * a method call?
 *
 * The checker resolves an ATTR callee FIELD-BEFORE-METHOD when the receiver
 * struct has a function-typed field of that name, and stamps the callee as
 * the field read it is: @c aux = the field index, @c rtype = the field's
 * function type. A method callee is never checked as an expression, so its
 * ATTR carries no function @c rtype -- that stamp is the whole test.
 *
 * Read where a CALL with an ATTR callee would otherwise be taken for a
 * method call: the VM's call compile (compiler.c) and the cancel plan's
 * operand walk (cancel_plan.c). The native backend's gate and emitter
 * dispatch a call through a value on the callee's CT_FUNC ctype BEFORE
 * their method arms -- the same stamp, read through ctype_of. The walkers
 * that resolve a method by NAME (escape.c, typecheck_defer.c,
 * typecheck_place.c) find none (the checker refuses a struct with a
 * function-typed field and a method of one name); escape.c classifies a
 * function-typed callee as a call through a value, except on a generic
 * owner, which it already reports conservatively as an unknown callee.
 */
bool velo_ast_call_is_field_value(const velo_ast_node_t *call);

/**
 * @brief Record that a folded `@sizeof` answered @p bytes for @p decl.
 *
 * The C backend emits one `_Static_assert` per entry, so the checker's guess is
 * checked against the C compiler that actually lays the type out (see @c
 * size_pins). Recording the same declaration twice is a no-op — a program
 * asking for one struct's size ten times pins it once.
 *
 * @param program The PROGRAM node being checked (the loader's merged node on a
 *                multi-file program).
 * @param decl    The STRUCT_DECL or ENUM_DECL whose size was answered.
 * @param bytes   The size the fold committed to.
 * @return false on allocation failure (nothing is recorded).
 */
bool velo_ast_add_size_pin(velo_ast_node_t *program,
                           const velo_ast_node_t *decl, int64_t bytes);

/**
 * @brief Deep-copy @p node and everything it owns. NULL-safe (returns NULL).
 *
 * For MONOMORPHIZATION: a generic task's body is checked once per
 * instantiation, and each instantiation needs its OWN copy of the tree — a node
 * carries one
 * @c rtype and one @c aux, so two instantiations cannot record their answers on
 * the same node. That single slot is the reason a generic body cannot be
 * checked concretely today, and the reason a generic struct with methods is
 * limited to one instantiation.
 *
 * Borrowed slices (@c text, @c doc, the comments, the module provenance) are
 * SHARED with the original: they point into the token list's source copy, which
 * outlives every clone. What is deliberately NOT copied is @c rtype — it starts
 * NULL on the copy, because the whole point is that this instantiation resolves
 * its own types.
 *
 * The copy is owned by the caller. A PROGRAM node is not a valid argument: its
 * pools (@c actions, @c aux_tokens, @c owned_texts, @c owned) are not
 * copyable. Clone the declarations under it instead.
 */
velo_ast_node_t *velo_ast_clone(const velo_ast_node_t *node);

/**
 * @brief Comparison @p i's code (@ref velo_ast_chain_op_t) of the
 *        VELO_AST_CHAIN @p n.
 */
velo_ast_chain_op_t velo_ast_chain_op(const velo_ast_node_t *n, size_t i);

/**
 * @brief Has the checker appended @p n's links (VELO_AST_CHAIN)? A backend
 *        sees only a linked chain.
 */
bool velo_ast_chain_linked(const velo_ast_node_t *n);

/**
 * @brief Does a CHAIN link read operand @p e as a clone rather than through a
 *        VELO_AST_CHAIN_REF? Exactly the literals, which every backend reads
 *        by kind (`x is None`, a constant `==`) and which cost nothing to
 *        repeat. Every other operand is evaluated once into its reference.
 */
bool velo_ast_chain_operand_cloned(const velo_ast_node_t *e);

/**
 * @brief The operands of the linked VELO_AST_CHAIN @p n that its links read
 *        through a VELO_AST_CHAIN_REF, as a bit mask (bit k = operand k):
 *        exactly the operands a backend evaluates ahead of the links.
 */
uint32_t velo_ast_chain_refs(const velo_ast_node_t *n);

/**
 * @brief Stamps @p line / @p col onto @p node and its whole subtree.
 *
 * For a tree whose own positions are not the ones a reader would recognise. Two
 * callers, one rule: the f-string desugar (its sub-lexed tree indexes a
 * synthesized buffer that exists in no file) and a folded `const` (its value is
 * CLONED from a declaration that is often in another module). Left unstamped,
 * either reports a diagnostic against a line the author never wrote.
 */
void velo_ast_stamp_position(velo_ast_node_t *node, uint32_t line,
                             uint32_t col);

/**
 * @brief Sets @c expanded_from to @p frame on @p node and its whole subtree
 *        (the same a/b/c/items recursion as @ref velo_ast_stamp_position,
 *        never @c metas/@c actions/@c result_type), and captures @p node's
 *        CURRENT @c line/@c col into @c tmpl_line/@c tmpl_col before doing so.
 *
 * This does NOT itself move @c line/@c col — @p frame is what lets a
 * diagnostic ALSO name the expansion it came through — but the
 * template tier's caller (macro_expand) calls @ref velo_ast_stamp_position
 * right after this one, to move @c line/@c col to the call site for every
 * OTHER consumer (codegen fault sites, the VM's position table, ...); this
 * function runs FIRST so that overwrite has something to save. The procedural
 * tier (macro_expand_procedural) never makes that second call, so for it @c
 * tmpl_line/@c tmpl_col simply equal @c line/@c col — see their own doc on
 * @c velo_ast_node_t. Opaque by design: this function never reads @p frame,
 * only copies the pointer, so it needs no definition of `struct
 * velo_macro_expansion` (owned by typecheck.c alone).
 */
void velo_ast_stamp_expansion(velo_ast_node_t *node,
                              const struct velo_macro_expansion *frame);

/**
 * @brief Give @p node to @p program to own and reap.
 *
 * For a subtree the meta layer expanded away (which must NOT be freed on the
 * spot — a later pass may still hold a pointer into it), and for a
 * MONOMORPHIZED CLONE (which stays IN the tree: set @c prog_owned on it, so its
 * parent's free leaves it to this pool). NULL-safe on @p node.
 *
 * @return false only on allocation failure (the caller then still owns @p
 * node).
 */
bool velo_ast_own(velo_ast_node_t *program, velo_ast_node_t *node);

/**
 * @brief Records @p frame in @p program's `@macro` expansion pool.
 *
 * Every frame @ref macro_push_expansion_frame (typecheck.c) mints is pushed
 * here rather than kept on a per-call structure, so its lifetime matches the
 * PROGRAM's rather than one typecheck call's — see @c frame_pool's own doc for
 * why. Opaque like @c expanded_from itself: this
 * function never reads @p frame, only stores the pointer.
 *
 * @return false only on allocation failure (the caller then still owns @p
 * frame and must free it).
 */
bool velo_ast_pool_macro_frame(velo_ast_node_t *program,
                               const struct velo_macro_expansion *frame);

/**
 * @brief Free @p program's expansion pools — the synthesized lexemes, the
 *        orphaned subtrees, and the `@macro` expansion frames — and empty
 *        them. NULL-safe.
 *
 * @ref velo_ast_free already does this. It is public for the ONE node that is
 * not freed that way: the module loader's merged PROGRAM, which borrows its
 * items and metas wholesale and so is freed shallowly — but which is also the
 * node the checker expands ON, so it is where a multi-file program's expansions
 * accumulate.
 */
void velo_ast_free_expansions(velo_ast_node_t *program);

/**
 * @brief Is declaration @p decl in scope from module @p from_mod?
 *
 * The import SCOPE rule, and deliberately the only copy of it. A name is in
 * scope from its own module, or where that module's name was imported — so
 * `from X import a` makes exactly `a` reachable, not the rest of X. A
 * monomorphized clone (@c mono_clone) is exempt: its name is the front end's,
 * not any module's.
 *
 * It reads the @c VELO_AST_IMPORT nodes the loader carries in @p program's
 * items (an import with no items is `import *` — every name of that module).
 * That is why the rule can live here, on a pure AST query, rather than in the
 * checker: the checker AND both backends must agree on it or they diverge —
 * the backends decide whether a user task shadows a native builtin, and a
 * shadow the checker did not see would lower a call the checker typed as
 * something else. All three have the PROGRAM, so all three can ask.
 *
 * A program the loader never merged (a single file, a directly-parsed test
 * case) has every node at module 0 and no imports, so everything is visible —
 * the rule costs it nothing.
 *
 * @param program  The merged PROGRAM node (its items hold the imports).
 * @param from_mod @c mod_id of the module the name is written in.
 * @param decl     The declaration being reached (NULL => visible; a guard for
 *                 a caller with nothing to ask about, not a live case).
 */
bool velo_ast_visible_from(const velo_ast_node_t *program, uint16_t from_mod,
                           const velo_ast_node_t *decl);

/**
 * @brief Whether @p decl is one of the AMBIENT builtin error structs
 * (IoError, ValueError, RefineError, EOFError, StopIteration): a
 * checker-minted `error` struct whose first field is a `str` text and whose
 * second is `code: int`.
 * They declare no `__str__`; a fallible `main`'s error line reads the text
 * (render.h's velo_lang_render_main_error). NULL answers false.
 */
bool velo_ast_is_ambient_error(const velo_ast_node_t *decl);

/**
 * @brief Whether a struct or task declaration is generic: its type-parameter
 * list (child @c c) holds at least one name. Other declaration kinds carry no
 * @c c, so they answer false and a loop over program items may ask any item.
 *
 * @param decl The declaration (NULL => false).
 * @return true when @p decl declares type parameters.
 */
bool velo_ast_decl_is_generic(const velo_ast_node_t *decl);

/**
 * @brief Whether @p decl is reachable from module @p from_mod under the LOCAL
 * name @p name — the name a reader writes, which a `from X import y as z` makes
 * DIFFER from the decl's real name.
 *
 * The superset of velo_ast_visible_from that every flat-name lookup uses: it is
 * `visible_from` when @p name is the decl's real name (own module / `import *`
 * / unaliased import), plus the alias case (`from X import <real> as <name>`).
 * The ONE owner of "reachable under a local name".
 */
bool velo_ast_reachable_as(const velo_ast_node_t *program, uint16_t from_mod,
                           const velo_ast_node_t *decl, const char *name,
                           uint32_t len);

/**
 * @brief How many times @ref velo_ast_reachable_as has run, process-wide. A
 *        test hook: a scaling pin compares it across program sizes, since a
 *        lookup that tested every declaration's scope would grow with them.
 */
size_t velo_ast_reachable_as_calls(void);

/**
 * @brief Is this `read_tls`/`write_tls` park CALL the BYTE-typed twin
 * (`read_tls_bytes` / `write_tls_bytes`)? Decided from the call's RECORDED
 * types (the read's ok half, the write's data operand), never from the
 * spelling: an alias (`read_tls_bytes as rb`) or a dotted call is the same
 * operation. The ONE copy, read by the VM compiler (the fault-message bit
 * VELO_TLS_STEP_IS_BYTES_BIT) and by the C emitter's fault texts so the two
 * name a fault identically. Without recorded types (a node the
 * checker did not stamp) the answer is false, the str twin's default.
 *
 * @param call     the call node (rtype / argument rtype stamped by the checker)
 * @param is_write true for the write direction, false for the read
 */
bool velo_ast_tls_call_is_bytes(const velo_ast_node_t *call, bool is_write);

/**
 * @brief Whether a top-level declaration named @p text (length @p len) is
 * module-PRIVATE — a leading underscore. The ONE definition of the
 * marker; a private decl is reachable only from its own module.
 */
bool velo_ast_name_is_private(const char *text, uint32_t len);

/**
 * @brief The name of declaration @p decl as the programmer WROTE it, without
 * an instantiation: `Box` for the generic `Box[T]` AND for its monomorphized
 * clone `Box___G___int` (whose @c text is the mangled symbol and whose
 * @c src_name is `Box[int]`); @c text for every other declaration. The one
 * spelling the derived `__str__` opens with (`Box(7)`, never `Box___G___int(7)`
 * nor `Box[int](7)`), read by both backends. Writes the
 * length to @p *len.
 */
const char *velo_ast_decl_base_name(const velo_ast_node_t *decl, uint32_t *len);

/**
 * @brief Whether @p node's subtree BINDS or reassigns the name @p name (length
 * @p len) anywhere — a LET, a for/comprehension loop var, an `except … as`, a
 * `select` case capture, a match capture, or an assignment to a bare IDENT
 * (plain or augmented). The ONE definition of the language's name-write set,
 * shared by the checker (for-loop-variable immutability) and codegen (coop-for
 * bound stability). collect_locals (codegen.c) collects the same set in
 * collector form; keep the two in sync when adding a binding form.
 */
bool velo_ast_subtree_writes_name(const velo_ast_node_t *node, const char *name,
                                  uint32_t len);

/**
 * @brief velo_ast_subtree_writes_name, not counting a write for which
 * @p allowed answers true (it sees the writing node: a LET, FOR,
 * COMPREHENSION, CASE, ASSIGN or PATTERN). The same name-write set.
 */
bool velo_ast_subtree_writes_name_unless(
    const velo_ast_node_t *node, const char *name, uint32_t len,
    bool (*allowed)(const velo_ast_node_t *write));

/**
 * @brief The task capability flags (a bitset of @ref velo_task_flag) a task
 * body @p body DERIVES from what it uses: a `spawn` or a `with Domain()`
 * anywhere in it sets SPAWNS_TASKS|MESSAGING. 0 for a NULL body or one that
 * uses neither.
 *
 * The ONE rule for TASK_DECL::task_flags. The parser stamps it
 * on the tree it parsed; the checker re-stamps it on the FINAL tree (after
 * macro expansion, `@if` folding and item-macro synthesis), so a `With` or
 * `Spawn` a macro produced is counted exactly like a hand-written one.
 */
uint32_t velo_ast_task_flags_of(const velo_ast_node_t *body);

/**
 * @brief Whether MATCH node @p m is TOTAL — guaranteed to run SOME arm, so a
 * "no arm matched" fall-through is provably unreachable. True when the
 * checker already proved enum totality (`m->flag`, L4; also an irrefutable
 * tuple arm, or a sum subject with an unconditional arm per variant beside an
 * unguarded `case None:`) or any arm is an
 * unguarded wildcard/capture (always matches, whichever arm actually wins at
 * runtime). The ONE definition: the checker's
 * flow-typing (typecheck_stmt.c's `check_stmt` MATCH case) excludes the
 * pre-match entry state from its post-match type join exactly when this is
 * true, and codegen's `lower_native_match` must fold its C-variable
 * allocations the same way or the two can disagree about a name's type/
 * allocation after the match.
 */
bool velo_ast_match_is_total(const velo_ast_node_t *m);

/**
 * @brief Whether a statement `fault(msg)` diverts. FALLS_THROUGH: never.
 * STAMPED: when the checker stamped the call VELO_AST_CALL_BUILTIN_FAULT
 * (shadow-safe, recording pass). BY_NAME: STAMPED, or spelled `fault` where
 * the caller proved the name is the builtin (tc_fault_is_builtin_in).
 */
typedef enum velo_ast_fault_rule {
    VELO_AST_FAULT_FALLS_THROUGH = 0,
    VELO_AST_FAULT_STAMPED,
    VELO_AST_FAULT_BY_NAME,
} velo_ast_fault_rule_t;

/**
 * @brief Whether executing statement @p n is GUARANTEED to leave its
 * enclosing arm/block without falling through to whatever follows it there
 * (the DEFINITE-ASSIGNMENT sense: `return`/`fail`/`break`/
 * `continue`, a BLOCK that diverts, an unconditional `with` whose body
 * diverts, an `if`/`else` where both arms divert, a `fault(msg)` per @p fault,
 * or a MATCH that diverts — @ref velo_ast_match_diverts). Conservative the same
 * direction as typecheck.c's stmt_terminates: an unmodeled statement kind falls
 * through (returns false), so a shape this misses is only ever UNDER-recognized
 * as diverting.
 *
 * The ONE definition, shared by typecheck_annot.c's branch-merge
 * (`sym_merge`, which never folds a diverting arm's own exit into a match's
 * live-arm accumulator) and codegen.c's `lower_native_match` C-variable
 * fold, which must exclude the same arms or the two can disagree about
 * which arms even PARTICIPATE in a name's post-match type/allocation.
 */
bool velo_ast_stmt_diverts(const velo_ast_node_t *n,
                           velo_ast_fault_rule_t fault);

/**
 * @brief Whether BLOCK @p blk is guaranteed to divert (@ref
 * velo_ast_stmt_diverts) before falling off its end — any diverting
 * statement makes the rest of the block unreachable. NULL, or a non-BLOCK
 * node, is never diverting (matches typecheck_stmt_flow.c's block_diverts).
 */
bool velo_ast_block_diverts(const velo_ast_node_t *blk,
                            velo_ast_fault_rule_t fault);
/** WITH @p with's `session=` KWARG item (the value in @c a), or NULL. */
const velo_ast_node_t *velo_ast_with_session(const velo_ast_node_t *with);
/** WITH @p with's deadline expression, or NULL for an unbounded Domain:
 *  `Domain()` and `Domain(None)` alike. Every reader of "is this Domain
 *  bounded" asks here (the checker, the VM compiler, the C gate and
 *  emitter, the feature scans). */
const velo_ast_node_t *velo_ast_with_deadline(const velo_ast_node_t *with);

/**
 * @brief Whether MATCH node @p m is guaranteed to divert on every path
 * through it: every arm's body diverts (@ref velo_ast_block_diverts) AND
 * the match itself is TOTAL (@ref velo_ast_match_is_total — some arm is
 * guaranteed to run; otherwise falling through with no arm matched is
 * itself a live, non-diverting path).
 */
bool velo_ast_match_diverts(const velo_ast_node_t *m,
                            velo_ast_fault_rule_t fault);

/**
 * @brief The OR of every member value of @p edecl (a VELO_AST_ENUM_DECL) —
 * the bit universe of a `@flags` enum.
 *
 * The ONE definition of the mask: the checker types `~f` with it, and both
 * backends emit the bounded complement `mask & ~f` from it, so a complement
 * never carries bits outside the members' universe. 0 for a NULL/non-enum
 * node.
 */
int64_t velo_ast_enum_mask(const velo_ast_node_t *edecl);

/**
 * @brief The first member of @p edecl (a VELO_AST_ENUM_DECL) whose value does
 *        not fit a C `int`, or NULL when every member does.
 *
 * Member values span the full velo `int` range, but a C enum constant is an
 * `int` under C11: the one predicate behind (a) the native emitter's wide-enum
 * spelling, (b) the checker's `@sizeof` model of such an enum and (c) the
 * `@export` refusal (the mirror is a C enum whose values must fit 32 bits).
 */
const velo_ast_node_t *velo_ast_enum_wide_member(const velo_ast_node_t *edecl);

/**
 * @brief The source-level qualifier a dotted import binds: the alias for
 * `import X as Y` (Y), else the module name for `import X` (X).
 *
 * The ONE copy of that rule — every dotted-member lookup matches the base name
 * against @p text / @p len. @p imp must be a dotted `VELO_AST_IMPORT` node
 * (@c flag set); its @c text remains the real module name (loader + mangling).
 */
void velo_ast_import_qualifier(const velo_ast_node_t *imp, const char **text,
                               uint32_t *len);

/**
 * @brief Writes an indented, human-readable dump of @p node to @p out.
 *
 * For debugging and the Phase-1 front-end test; the format is not a stable
 * interface. NULL-safe (prints nothing).
 */
void velo_ast_dump(const velo_ast_node_t *node, FILE *out);

/**
 * @brief A short, stable-enough-for-tooling name for @p kind (e.g. "TASK"
 *        for @ref VELO_AST_TASK_DECL) -- @ref velo_ast_dump's own naming,
 *        exported so `tools/ast_census.sh`'s per-kind
 *        Opaque tally and any future AST-shaped diagnostic can print the
 *        same names @ref velo_ast_dump already does, rather than keeping a
 *        second copy of the switch. Never NULL: every @ref velo_ast_kind_t
 *        member has its own case today (verified by hand).
 *        The
 *        implementation's `switch` has NO `default:` case on purpose: the
 *        single `return "?"` sits AFTER the switch instead, so `-Wswitch`
 *        (not a silent runtime fallback this function would otherwise rely
 *        on) flags a future @ref velo_ast_kind_t addition that is missing a
 *        row here at COMPILE time.
 */
const char *velo_ast_kind_name(velo_ast_kind_t kind);

/**
 * @brief Mark the `+`s of @p assign's left spine when it reads `s = s + …` with
 *        the leftmost operand spelling the target: a name, a field chain
 *        (`b.s`) or a subscript by a name or a literal (`xs[i].s`), a
 *        loop-carried append. The match is on the spelling alone (the mark is
 *        a hint, see velo_ast_node_t.str_append).
 */
void velo_ast_stamp_str_append(velo_ast_node_t *assign);

/**
 * @brief Turn the ASSIGN @p n of the discard `_ = e` into its expression
 *        statement `e` with `flag` set, in place; any other node is left
 *        alone. `_` binds nothing: the parser, the checker and
 *        the AST reifier all mint the discard through this one rule.
 * @return @p n.
 */
velo_ast_node_t *velo_ast_assign_to_discard(velo_ast_node_t *n);

/* The walkers, the integer fold and call binding have their own headers;
 * including ast.h brings them in. */
#include "velo/lang/ast_bind.h"
#include "velo/lang/ast_fold.h"
#include "velo/lang/ast_visit.h"

#endif /* VELO_LANG_AST_H */
