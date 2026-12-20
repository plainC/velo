/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file ast_call_kind.h
 * @brief velo_ast_call_kind_t: the resolved kind of a CALL the checker
 *        records on its @c aux (velo/lang/ast.h includes it).
 */
#ifndef VELO_LANG_AST_CALL_KIND_H
#define VELO_LANG_AST_CALL_KIND_H

/**
 * @brief The resolved kind of a plain-name CALL (callee is an IDENT), recorded
 * on the CALL node's @c aux by the checker for the C code generator.
 *
 * The checker resolves what a call names (a user task, a struct constructor, or
 * a lowered builtin) and would otherwise discard it, forcing the backend to
 * re-derive it by string matching. It is recorded ONLY during the recording
 * check the C backend runs (@ref velo_lang_typecheck_types); the interpreters
 * re-resolve names and ignore it. A method call (callee is an ATTR) instead
 * uses
 * @c aux for its receiver struct index — the two never overlap, being
 * distinguished by callee kind. An unresolved / not-yet-lowered builtin keeps
 * the default @c aux == -1, which the backend treats as unsupported.
 */
typedef enum velo_ast_call_kind {
    VELO_AST_CALL_USER_TASK = 0, /**< a user task: `velo_user_<name>(…)`. */
    VELO_AST_CALL_STRUCT_CTOR,   /**< a struct constructor: `Name(fields)`. */
    VELO_AST_CALL_BUILTIN_LEN,   /**< the `len` builtin. */
    VELO_AST_CALL_BUILTIN_RANGE, /**< the `range` builtin. */
    /* String builtins the C backend lowers natively (one kind per builtin, like
     * len/range; the checker tags each after resolving it against the native
     * registry, so codegen never re-matches by name). */
    VELO_AST_CALL_BUILTIN_UPPER,      /**< `upper(s)` -> str. */
    VELO_AST_CALL_BUILTIN_LOWER,      /**< `lower(s)` -> str. */
    VELO_AST_CALL_BUILTIN_STRIP,      /**< `strip(s)` -> str. */
    VELO_AST_CALL_BUILTIN_FIND,       /**< `find(s, sub)` -> int. */
    VELO_AST_CALL_BUILTIN_CONTAINS,   /**< `contains(s, sub)` -> bool. */
    VELO_AST_CALL_BUILTIN_REPLACE,    /**< `replace(s, old, new)` -> str. */
    VELO_AST_CALL_BUILTIN_STARTSWITH, /**< `startswith(s, p)` -> bool. */
    VELO_AST_CALL_BUILTIN_ENDSWITH,   /**< `endswith(s, p)` -> bool. */
    VELO_AST_CALL_BUILTIN_ISDIGIT,    /**< `s.isdigit()` -> bool. */
    VELO_AST_CALL_BUILTIN_ISALPHA,    /**< `s.isalpha()` -> bool. */
    VELO_AST_CALL_BUILTIN_ISALNUM,    /**< `s.isalnum()` -> bool. */
    VELO_AST_CALL_BUILTIN_ISSPACE,    /**< `s.isspace()` -> bool. */
    VELO_AST_CALL_BUILTIN_LSTRIP,     /**< `s.lstrip([chars])` -> str. */
    VELO_AST_CALL_BUILTIN_RSTRIP,     /**< `s.rstrip([chars])` -> str. */
    VELO_AST_CALL_BUILTIN_RFIND,      /**< `s.rfind(sub)` -> int. */
    VELO_AST_CALL_BUILTIN_COUNT,      /**< `s.count(sub)` -> int. */
    VELO_AST_CALL_BUILTIN_INDEX,      /**< `s.index(sub)` -> int (fallible). */
    VELO_AST_CALL_BUILTIN_RINDEX,     /**< `s.rindex(sub)` -> int (fallible). */
    VELO_AST_CALL_BUILTIN_REMOVEPREFIX, /**< `s.removeprefix(p)` -> str. */
    VELO_AST_CALL_BUILTIN_REMOVESUFFIX, /**< `s.removesuffix(p)` -> str. */
    VELO_AST_CALL_BUILTIN_TITLE,        /**< `s.title()` -> str. */
    VELO_AST_CALL_BUILTIN_CAPITALIZE,   /**< `s.capitalize()` -> str. */
    VELO_AST_CALL_BUILTIN_SWAPCASE,     /**< `s.swapcase()` -> str. */
    VELO_AST_CALL_BUILTIN_ISLOWER,      /**< `s.islower()` -> bool. */
    VELO_AST_CALL_BUILTIN_ISUPPER,      /**< `s.isupper()` -> bool. */
    VELO_AST_CALL_BUILTIN_LJUST,        /**< `s.ljust(width[, fill])` -> str
                                         *   (fallible: a fill of not one char). */
    VELO_AST_CALL_BUILTIN_RJUST,        /**< `s.rjust(width[, fill])` -> str. */
    VELO_AST_CALL_BUILTIN_CENTER, /**< `s.center(width[, fill])` -> str. */
    VELO_AST_CALL_BUILTIN_ZFILL,  /**< `s.zfill(width)` -> str. */
    VELO_AST_CALL_BUILTIN_ORD,    /**< `ord(s)` -> int (fallible). */
    VELO_AST_CALL_BUILTIN_CHR,    /**< `chr(n)` -> str (fallible). */
    VELO_AST_CALL_BUILTIN_CHAR,   /**< `char(n)` -> char (fallible). */
    VELO_AST_CALL_BUILTIN_JOIN,   /**< `sep.join(xs: list[str])` -> str. */
    VELO_AST_CALL_BUILTIN_CHARS,  /**< `s.chars()` -> list[char]; a runtime
                                   receiver is `! ValueError`, a literal
                                   is compile-validated (infallible).
                                   */
    VELO_AST_CALL_BUILTIN_SPLIT,  /**< `s.split(sep[, maxsplit])` ->
                                   *   list[str]. Like CHARS/JOIN, the RET
                                   *   kinds can't spell list[str], so this is a
                                   *   dedicated opcode, not a native-table
                                   *   row. `sep` must be non-empty: an empty
                                   *   separator FAULTS (a bad-argument-value
                                   *   posture, the one `sock_read`'s bad `max`
                                   *   takes), never a checked `!` union -- see
                                   *   docs/http-server-design.md's S2 row. */
    VELO_AST_CALL_BUILTIN_RSPLIT, /**< `s.rsplit(sep[, maxsplit])` -> list[str]:
                                   SPLIT's shape, the separators taken from
                                   the right. */
    VELO_AST_CALL_BUILTIN_SPLITLINES, /**< `s.splitlines()` -> list[str];
                                       splits on \n, \r\n and a lone \r, no
                                       trailing empty element after a final
                                       newline. Never faults (no argument to
                                       validate). */
    /* Scalar/string conversions. `int`/`float` of a string are fallible. */
    VELO_AST_CALL_BUILTIN_STR,   /**< `str(x)` -> str. */
    VELO_AST_CALL_BUILTIN_INT,   /**< `int(x)` -> int. */
    VELO_AST_CALL_BUILTIN_FLOAT, /**< `float(x)` -> float. */
    /** `format(value, spec)` -> str. The f-string desugar
     *  emits this for a `{expr:spec}` hole; also a plain user-facing builtin.
     */
    VELO_AST_CALL_BUILTIN_FORMAT,
    /** `id(x)` -> int: WHICH struct object @c x is, not what it holds. Stable
     *  for the object's lifetime, and deliberately not `==` (which a struct
     *  may redefine structurally via `__eq__`). */
    VELO_AST_CALL_BUILTIN_ID,
    /** `hash(x)` -> int: a hashable scalar's 64-bit hash (int/bool/char/enum/
     *  str). NOT float (unhashable). A struct hashes via `x.__hash__()`.
     */
    VELO_AST_CALL_BUILTIN_HASH,
    /* Arithmetic builtins (non-fallible). libm itself is NOT here — sqrt/sin/
     * cos/tan/exp/log/pow and floor/ceil are the `math` stdlib module, bound to
     * C by @extern, and reach a backend as ordinary task calls. These four are
     * what a C signature cannot express.
     */
    VELO_AST_CALL_BUILTIN_ROUND,  /**< `round(x)` -> int (half-to-even). */
    VELO_AST_CALL_BUILTIN_ABS,    /**< `abs(x)` -> same numeric type. */
    VELO_AST_CALL_BUILTIN_MIN,    /**< `min(…)` -> same numeric type. */
    VELO_AST_CALL_BUILTIN_MAX,    /**< `max(…)` -> same numeric type. */
    VELO_AST_CALL_BUILTIN_SUM,    /**< `sum(it, start)` -> int, or float when
                                   *   the elements or the start are, folded
                                   *   left to right;
                                   *   the checker supplies a missing start. */
    VELO_AST_CALL_BUILTIN_APPEND, /**< `append(list, x)` -> None (mutates). */
    VELO_AST_CALL_BUILTIN_POP,    /**< `xs.pop()` -> the last element
                                   *   (mutates; faults on an empty list). */
    VELO_AST_CALL_BUILTIN_LIST_INSERT,  /**< `xs.insert(i, v)` -> None (mutates;
                                         *   i clamps, a negative i counts from
                                         *   the end). */
    VELO_AST_CALL_BUILTIN_LIST_REVERSE, /**< `xs.reverse()` -> None (mutates).
                                         */
    VELO_AST_CALL_BUILTIN_CLEAR,        /**< `xs.clear()`, `s.clear()` and
                                         *   `d.clear()` -> None (mutates). */
    VELO_AST_CALL_BUILTIN_LIST_SORT,    /**< `xs.sort()` / `xs.sort(reverse=b)`
                                         *   -> None (mutates; a stable sort of
                                         *   an int, float, str, char or bool
                                         *   element). */
    VELO_AST_CALL_BUILTIN_LIST_INDEX,   /**< `xs.index(x)` -> int, the first
                                         *   position of x (faults when x is
                                         *   not in the list). */
    VELO_AST_CALL_BUILTIN_LIST_COUNT,   /**< `xs.count(x)` -> int. */
    VELO_AST_CALL_BUILTIN_LIST_REMOVE,  /**< `xs.remove(x)` -> None (mutates;
                                         *   the first x goes, the later
                                         *   elements move down; faults when x
                                         *   is not in the list). */
    VELO_AST_CALL_BUILTIN_LIST_CONCAT,  /**< `xs + ys` -> a new List (neither
                                         *   operand is changed or aliased). */
    VELO_AST_CALL_BUILTIN_LIST_REPEAT,  /**< `xs * n` -> a new List, xs
                                         *   repeated n times (empty for n <=
                                         *   0); items are (xs, n). */
    VELO_AST_CALL_BUILTIN_LIST_REPEAT_LEFT, /**< `n * xs`: items are (n, xs),
                                             *   the source order. */
    VELO_AST_CALL_BUILTIN_LIST_REPEAT_IN,   /**< `xs *= n` -> None (mutates). */
    VELO_AST_CALL_BUILTIN_LIST_EXTEND,  /**< `xs.extend(ys)` -> None (mutates;
                                         *   appends ys's elements as of the
                                         *   call, so `xs.extend(xs)` doubles
                                         *   it). */
    VELO_AST_CALL_BUILTIN_SET_REMOVE,   /**< `s.remove(x)` -> None (mutates;
                                         *   faults when x is not present). */
    VELO_AST_CALL_BUILTIN_SET_ADD,      /**< `add(set, x)` -> None (mutates). */
    VELO_AST_CALL_BUILTIN_SET_DISCARD,  /**< `s.discard(x)` -> None (mutates;
                                         *   no fault when x is absent). */
    VELO_AST_CALL_BUILTIN_SET_POP,      /**< `s.pop()` -> the last element in
                                         *   insertion order (mutates; faults
                                         *   on an empty set). */
    VELO_AST_CALL_BUILTIN_DICT_POP,     /**< `d.pop(k[, default])` -> V
                                         *   (mutates; a missing k with no
                                         *   default faults as `d[k]` does). */
    VELO_AST_CALL_BUILTIN_DICT_POPITEM, /**< `d.popitem()` -> Tuple[K, V], the
                                         *   last entry in insertion order
                                         *   (mutates; faults when empty). */
    VELO_AST_CALL_BUILTIN_SET_BULK,     /**< `union(a, b)`, `update(a, b)`,
                                         *   `issubset(a, b)`, ...: the Set
                                         *   algebra (velo/lang/set_bulk.h
                                         *   names the form and op). */
    VELO_AST_CALL_BUILTIN_DICT_BULK,    /**< `union(d, o)` (`d | o`) and
                                         *   `update(d, o)` (`d |= o`): the
                                         *   Dict merge, the right side wins
                                         *   (velo/lang/set_bulk.h). */
    VELO_AST_CALL_BUILTIN_SET_CONTAINS, /**< `contains(set, x)` -> bool. */
    /* Dict view methods (like chars(): the RET kinds can't spell List[K]/V, so
     * each is a dedicated opcode + codegen helper, not a native-table entry).
     */
    VELO_AST_CALL_BUILTIN_DICT_KEYS, /**< `d.keys()` -> list[K] (insertion). */
    VELO_AST_CALL_BUILTIN_DICT_VALUES, /**< `d.values()` -> list[V]. */
    VELO_AST_CALL_BUILTIN_DICT_GET,    /**< `d.get(k, default)` -> V. */
    /** The HIDDEN struct-invariant fault (name in
        velo/lang/native.h). Never written by a user — the checker splices a
        call of it after a field write that could break the invariant, and
        both backends lower it into the fault their other faulting sites
        already use. */
    VELO_AST_CALL_BUILTIN_INVARIANT_FAULT,
    /** `Array[F32](n)` / `Array[F32, 8]()` / `Tensor[F32, [2, 3]]()` — a
        zero-filled storage block (shaped in T4). The bracket is
        an INDEX shell the CHECKER decides the meaning of (the T1 precedent),
        so this tag is how a backend recognises the construction without
        re-deriving that decision; the block's format and SHAPE come off the
        call node's own recorded ARRAY type. ONE tag for both spellings, because
        `Array[F32, 8]` and `Tensor[F32, [8]]` are one type. */
    VELO_AST_CALL_BUILTIN_ARRAY_NEW,
    /** `t.reshape[2, 3]()` — a ZERO-COPY view with a new shape over the same
        block. The target shape is the call node's recorded
        type; the receiver is @ref velo_ast_view_recv. Faults at run time if
        the receiver is not contiguous (only a transposed view is not), which
        is the one thing about a reshape the type cannot say. */
    VELO_AST_CALL_BUILTIN_TENSOR_RESHAPE,
    /** `t.transpose()` — a ZERO-COPY view with every axis reversed. */
    VELO_AST_CALL_BUILTIN_TENSOR_TRANSPOSE,
    /** `t.slice[1, 3]()` — a ZERO-COPY, rank-preserving view of a half-open
        range on axis 0. The bounds are @ref velo_ast_view_arg 0 and 1; both
        folded to constants by the checker (which is what makes the result
        shape static) and re-evaluated as ordinary int expressions by each
        backend, whose view helper re-checks them against the live shape. An
        OPTIONAL third arg (@ref velo_ast_view_arg 2) is a
        positive-only, compile-time-constant stride: `t.slice[1, 9, 2]()`.
        Absent, it is 1 — the pre-S2 behaviour, unchanged. */
    VELO_AST_CALL_BUILTIN_TENSOR_SLICE,
    /** `a.matmul(b)` — a NEW rank-2 tensor holding the matrix product. The
       receiver is @ref velo_ast_view_recv; the right operand is the call's one
       argument. The result SHAPE is the call node's recorded type, as an
       ARRAY_NEW's is. */
    VELO_AST_CALL_BUILTIN_TENSOR_MATMUL,
    /** `a.matmul_accel(b)` — the SAME operation, the same acceptance rules and
        the same result shape, differing in exactly one thing: it permits the
        delegation seam to answer, so the reduction may be reassociated and the
        low bits may differ from `matmul`'s (DEC-T6-2(b) and
        DEC-T6-3(b)). With no delegate compiled in it IS `matmul`, bit for bit.
        Both backends read the two kinds through one arm and differ only in the
        flag they pass the kernel. */
    VELO_AST_CALL_BUILTIN_TENSOR_MATMUL_ACCEL,
    /** `t.sum()` — the sum of every element, in row-major logical order, as
        velo's `float` (a float-format receiver) or `int` (an integer one).
        Allocates nothing. */
    VELO_AST_CALL_BUILTIN_TENSOR_SUM,
    /** `t.relu()` — a NEW tensor of the receiver's own type, each element
        clamped at zero. Elementwise, so the emitter's FUSION pass may absorb
        it into a chain (`(a * b + c).relu()`). */
    VELO_AST_CALL_BUILTIN_TENSOR_RELU,
    /** `t.exp()` / `t.log()` / `t.sigmoid()` / `t.tanh()` — the
        elementwise transcendental kernels (classifier slice C4),
        exact mirrors of `t.relu()` in every structural way: a NEW tensor of
        the receiver's own (FLOAT-CLASS ONLY — checked at `check_tensor_kernel`,
        typecheck_call.c) type, no arguments, and elementwise so the emitter's
        FUSION pass may absorb one into a chain the same way it absorbs a
        `relu()` tail. They share ONE run-time kernel core
        (`velo_tensor_unaryfn`, tensorkern.h) selected by a
        `velo_tensor_unary_op_t` rather than one core each, the same
        economy `matmul`/`matmul_accel` take with their one `may_delegate`
        flag — see `velo_ast_tensor_unary_op` below for how a call kind maps
        to that selector. */
    VELO_AST_CALL_BUILTIN_TENSOR_EXP,
    VELO_AST_CALL_BUILTIN_TENSOR_LOG,
    VELO_AST_CALL_BUILTIN_TENSOR_SIGMOID,
    VELO_AST_CALL_BUILTIN_TENSOR_TANH,
    /** `t.erf()` / `t.gelu()` — two more members of the same elementwise
        family: the same shape, the same float-class rule,
        the same fusion leaf. */
    VELO_AST_CALL_BUILTIN_TENSOR_ERF,
    VELO_AST_CALL_BUILTIN_TENSOR_GELU,
    /** `t.gelu(approximate="tanh")`: the tanh form, a member of the same
        family; the keyword is a string literal folded by the checker. */
    VELO_AST_CALL_BUILTIN_TENSOR_GELU_TANH,
    /** `t.softmax()` / `t.softmax(axis=k[, causal=c])` — a NEW tensor of
        the receiver's type, each lane along `axis` normalised to sum to 1
        (tensorkern_nn.h). Operands are read back through
        `velo_ast_call_kwarg`. */
    VELO_AST_CALL_BUILTIN_TENSOR_SOFTMAX,
    /** `t.layer_norm(g, b[, eps=e])` / `t.rms_norm(g[, eps=e])` — a NEW
        tensor of the receiver's type, each lane along the last axis
        normalised, then scaled by `g` (and shifted by `b`). */
    VELO_AST_CALL_BUILTIN_TENSOR_LAYER_NORM,
    VELO_AST_CALL_BUILTIN_TENSOR_RMS_NORM,
    /** `t.take(ids)` — a NEW tensor of the receiver's format: the elements
        (rank 1) or rows (rank 2) at a `List[int]` of ids, in order. */
    VELO_AST_CALL_BUILTIN_TENSOR_TAKE,
    /** `t.max()` / `t.argmax()` — the largest element (a `float` or an
        `int`, the receiver's class) / its row-major position (`int`); a NaN
        ranks above every number, the first of equals wins. */
    VELO_AST_CALL_BUILTIN_TENSOR_MAX,
    VELO_AST_CALL_BUILTIN_TENSOR_ARGMAX,
    /** `t.top_k(k)` — the positions of the k largest elements of a rank-1
        tensor, largest first, ties to the lower position (`List[int]`). */
    VELO_AST_CALL_BUILTIN_TENSOR_TOP_K,
    /** `t.normalize([eps=e])` — each lane along the last axis divided by its
        L2 norm (at least eps). */
    VELO_AST_CALL_BUILTIN_TENSOR_NORMALIZE,
    /** `t.mean()` — the full reduce, `sum()/count`, as velo's `float` (ONE
        division against `sum()`'s own accumulator). FLOAT-CLASS ONLY
        (checked at `check_tensor_kernel`, typecheck_call.c). Allocates
        nothing — the SAME shape `t.sum()` has, differing only in the division
        and the dtype refusal (classifier slice C5). */
    VELO_AST_CALL_BUILTIN_TENSOR_MEAN,
    /** `t.sum(axis=k)` — a NEW rank-1 tensor of the receiver's own type,
        reducing a RANK-2 receiver's axis @c k (0 or 1) into the extent of
        the OTHER axis (classifier slice C5). Both storage
        classes, mirroring the full reduce's own duality. The one argument is
        a KEYWORD (`axis=`), the call node's sole item, told apart from
        matmul's one POSITIONAL argument by @ref
        velo_ast_call_is_tensor_axis_reduce's own callers re-checking the
        item's AST kind (`VELO_AST_KWARG`). */
    VELO_AST_CALL_BUILTIN_TENSOR_SUM_AXIS,
    /** `t.mean(axis=k)` — the SAME shape as `sum(axis=k)`, differing only in
        dividing the reduced axis's accumulator by its extent once before the
        store, and in being FLOAT-CLASS ONLY (mirroring bare `mean()`'s own
        refusal). */
    VELO_AST_CALL_BUILTIN_TENSOR_MEAN_AXIS,
    /* The `bytes` conversions (docs/bytes-design.md §5).
       Each is a method rewritten to its free form with the receiver riding
       items[0] (the chars() shape), or the constructor call; a backend
       dispatches off the recorded kind, never the name. */
    /** `s.encode()` -> bytes: the IDENTITY at the representation level (a
        velo str IS UTF-8 bytes, DEC-B-5) — neither backend emits a runtime
        call; the value is rebound under the bytes static type. */
    VELO_AST_CALL_BUILTIN_ENCODE,
    /** `b.decode()` -> str, validating UTF-8 through utf8.h's ONE
        velo_utf8_validate. A LITERAL receiver is decided at compile time
        (valid: a plain infallible str; invalid: a checker error); a RUNTIME
        receiver is `str ! ValueError{text: "invalid UTF-8", code: the byte
        offset of the first ill-formed sequence}` (DEC-B-6). */
    VELO_AST_CALL_BUILTIN_DECODE,
    /** `b.hex()` -> str: two lowercase hex digits per byte, "" for b"".
        Never faults (DEC-B-8). */
    VELO_AST_CALL_BUILTIN_BYTES_HEX,
    /** `bytes(xs: List[int])` / `bytes(a: Array[U8])` -> bytes: a COPY. The
        two forms are told apart by items[0]'s recorded type (the str()
        constructor's own Array arm). The list form FAULTS `bytes() needs
        byte values 0..255` on an element outside 0..255 (DEC-B-12, chr()'s
        posture; a literal list is checked at compile time); the array form
        is the twin of str(Array[U8]) (DEC-B-9), same helper. */
    VELO_AST_CALL_BUILTIN_BYTES,
    /** The bare zero-argument `set()`: an UNSHADOWED call, so the
        tag is the checker's resolution -- a backend never re-matches the name.
        The element type rides the call node's recorded `Set[T]` (the
        expected type, or the join / return it adopted), like an empty set
        literal's. */
    VELO_AST_CALL_BUILTIN_SET_EMPTY,
    /** The conversion `set(xs)` of a `List[T]`: an UNSHADOWED
        one-argument call, tagged by the checker so a backend never re-matches
        the name. The set's element type is the list's; the set keeps the
        list's first-occurrence order (dedup by value), as the VM's
        SET_FROM_LIST does. */
    VELO_AST_CALL_BUILTIN_SET_FROM_LIST,
    /** `x.copy()` (docs/mutability-design.md 2.1): the builtin
        SHALLOW copy of a List / Dict / Set / struct / sum / protocol / Array
        -- a NEW top-level object whose members are shared with the original.
        The receiver rides items[0] (the method rewrite's free form); the
        result type is the receiver's. A tuple, a str and every other kind
        are refused by the checker, so a backend only ever sees the seven. */
    VELO_AST_CALL_BUILTIN_COPY,
    /** `x.deepcopy()` (docs/mutability-design.md 2.3): the
        builtin DEEP copy of a List / Dict / Set / tuple / struct / sum /
        protocol / Array -- every mutable member re-minted, aliases inside
        the value preserved (one seen map per call), a Chan / future shared,
        a function value copied by its capture layout. Its own kind, not a
        flag on COPY: the two take different opcodes and different native
        gates, and every reader names exactly one of them. The receiver
        rides items[0]; the result type is the receiver's. A File / Socket
        member is refused by the checker (the DEEPCOPY crossing edge). */
    VELO_AST_CALL_BUILTIN_DEEPCOPY,
    /* The shared collections (velo/lang/shared_coll.h). A method rides its
       free form with the handle at items[0]; a backend dispatches off the
       recorded kind, never the name. */
    /** `shared Dict[K, V]()` / `shared Set[T]()` (the callee is the
        qualified TYPE node), or an empty `{}` in a shared slot (rewritten to
        a pinned `shared()` callee): a new empty handle of the call's
        recorded type. */
    VELO_AST_CALL_BUILTIN_SHARED_NEW,
    /** `shared Dict[K, V](d)` -> a new handle holding a copy of Dict @c d's
        entries; `shared List[T](xs)` -> one holding List @c xs's elements,
        in order. */
    VELO_AST_CALL_BUILTIN_SHARED_OF,
    /** `d.get(k, default)` on a shared Dict -> V. */
    VELO_AST_CALL_BUILTIN_SHARED_GET,
    /** `s.add(x)` on a shared Set -> None. */
    VELO_AST_CALL_BUILTIN_SHARED_ADD,
    /** `s.remove(x)` on a shared Set -> None; a missing element faults as
        `Set.remove` does. */
    VELO_AST_CALL_BUILTIN_SHARED_REMOVE,
    /** `len(d)` / `len(s)` on a shared handle -> int. */
    VELO_AST_CALL_BUILTIN_SHARED_LEN,
    /** A mutating bulk op on a shared handle with a PLAIN source -> None:
        `update(s, t)` (`s |= t`, `s.update(t)`, `d |= o`, `d.update(o)`),
        `difference_update(s, t)` (`s -= t`), `intersection_update(s, t)`
        (`s &= t`) and a shared List's `extend(xs, ys)`; ONE commit each
        (velo_lang_shared_store_many, ...). */
    VELO_AST_CALL_BUILTIN_SHARED_BULK,
    /** `copy(h)` on a shared handle -> the PLAIN Set / Dict of one snapshot
        of its entries (velo_lang_shared_walk): `h.copy()`, and the operand
        the checker wraps wherever a non-mutating op, a subset test or a
        bulk source reads a shared one. */
    VELO_AST_CALL_BUILTIN_SHARED_COPY,
    /** `d.setdefault(k, v)` on a Dict -> V: the value at k, after storing v
     *  there when k is absent. */
    VELO_AST_CALL_BUILTIN_DICT_SETDEFAULT,
    /** `setdefault(h, k, v)` on a shared Dict: one get-or-insert commit (in
     *  its transaction block, a buffered one). */
    VELO_AST_CALL_BUILTIN_SHARED_SETDEFAULT,
    /** `append(xs, v)` on a shared List -> None: v at the next index, one
     *  commit. */
    VELO_AST_CALL_BUILTIN_SHARED_APPEND,
    /** `pop(xs)` on a shared List -> T: removes and returns the last
     *  element; an empty list faults as `List.pop` does. */
    VELO_AST_CALL_BUILTIN_SHARED_POP,
    /* The served Dict (velo/lang/served.h, docs/owner-dict-design.md). The
       checker rewrites every op on one (`d[k]`, `d[k] = v`, `d[k] += v`,
       `del d[k]`, `k in d`, `len(d)`, `d.get(k, v)`) into a flagged call of
       a reserved name (VELO_NAT_SERVED_*), the handle at items[0]: each op
       is ONE request and one reply, so ONE call node is one park position
       (velo_ast_call_kind_is_served_op). */
    /** `served Dict[K, V]()`, or `{}` in a served slot -> a new handle. */
    VELO_AST_CALL_BUILTIN_SERVED_NEW,
    /** `served Dict[K, V](d)` -> a new handle holding a copy of Dict @c d's
        entries. Like NEW, it does not park. */
    VELO_AST_CALL_BUILTIN_SERVED_OF,
    /** `d[k]` -> V; a missing key faults as a Dict's does. */
    VELO_AST_CALL_BUILTIN_SERVED_GET,
    /** `d.get(k, default)` -> V. */
    VELO_AST_CALL_BUILTIN_SERVED_GET_OR,
    /** `k in d` -> bool (`not in` keeps its UNARY `not` around it). */
    VELO_AST_CALL_BUILTIN_SERVED_HAS,
    /** `len(d)` -> int. */
    VELO_AST_CALL_BUILTIN_SERVED_LEN,
    /** `d[k] = v` -> None. */
    VELO_AST_CALL_BUILTIN_SERVED_SET,
    /** `del d[k]` -> None; a missing key faults as a Dict's does. */
    VELO_AST_CALL_BUILTIN_SERVED_DEL,
    /** `d[k] op= v` -> None, ONE op the owner applies (read and write);
        a fourth operand, an int literal, keeps the augmented token
        (velo_lang_served_update_token). */
    VELO_AST_CALL_BUILTIN_SERVED_UPDATE,
    /** `fault(msg)` -> None: the running task faults at this call, with
     *  @c msg as the fault line's message, on both backends. */
    VELO_AST_CALL_BUILTIN_FAULT,
    /** `exit(code=0)` -> None: the process ends with @c code after the
     *  cleanup of every task; the caller unwinds as for a fault. */
    VELO_AST_CALL_BUILTIN_EXIT,
    /** `open(p, m, perm=n)` after the checker moved `perm=` to the third
     *  operand: stamped by that rewrite alone (never by reflect/reify), so a
     *  later check of the same tree tells it from a written third
     *  positional. */
    VELO_AST_CALL_BUILTIN_OPEN_PERM,
    /* The bytes <-> Array conversions (velo/lang/bytesconv.h). A backend
       dispatches off the recorded kind AND the callee's shape (an Array
       method's `aux` is shared with a struct method's receiver index),
       never the name alone. */
    /** `a.to_le_bytes()` -> bytes: an Array/Tensor's elements in row-major
        order, each in its storage format's own bits, little-endian. The
        receiver is @ref velo_ast_view_recv. */
    VELO_AST_CALL_BUILTIN_ARRAY_TO_LE_BYTES,
    /** `Array[fmt].from_le_bytes(b)` -> a NEW dynamic `Array[fmt]` of
        `len(b)` over the element size elements, the format the call's
        recorded type. FAULTS when `b` is empty or not a whole number of
        elements. The bracket under the callee is never evaluated. */
    VELO_AST_CALL_BUILTIN_ARRAY_FROM_LE_BYTES,
    /** `fs.read_into(f, pos, a)` -> `int ! IoError`: the bytes of `f` from
        `pos` stored straight into `a`'s elements, the count of bytes read
        the ok half. The callee is the declared `fs` row (any spelling);
        items are the File, the position and the Array. */
    VELO_AST_CALL_BUILTIN_FS_READ_INTO,
    /** `t.sqrt()` / `t.log2()` / `t.log10()` / `t.log1p()` / `t.expm1()` /
        `t.exp2()` / `t.sin()` / `t.cos()` — libm rows of the same family
        (the same shape, float-class rule and fusion leaf; each is the C
        function the scalar `math` module binds). */
    VELO_AST_CALL_BUILTIN_TENSOR_SQRT,
    VELO_AST_CALL_BUILTIN_TENSOR_LOG2,
    VELO_AST_CALL_BUILTIN_TENSOR_LOG10,
    VELO_AST_CALL_BUILTIN_TENSOR_LOG1P,
    VELO_AST_CALL_BUILTIN_TENSOR_EXPM1,
    VELO_AST_CALL_BUILTIN_TENSOR_EXP2,
    VELO_AST_CALL_BUILTIN_TENSOR_SIN,
    VELO_AST_CALL_BUILTIN_TENSOR_COS,
    /** `t.abs()` / `abs(t)` — RELU's shape (one receiver, no arguments, a
        float and an integer arm), the integer arm being the scalar `abs`'s own
        wrapping rule. */
    VELO_AST_CALL_BUILTIN_TENSOR_ABS,
    /** `t.tan()` / `t.asin()` / `t.acos()` / `t.atan()` / `t.sinh()` /
       `t.cosh()` / `t.floor()` / `t.ceil()` / `t.trunc()` -- more rows of the
        elementwise unary family (one receiver, no arguments, float
        storage). */
    VELO_AST_CALL_BUILTIN_TENSOR_TAN,
    VELO_AST_CALL_BUILTIN_TENSOR_ASIN,
    VELO_AST_CALL_BUILTIN_TENSOR_ACOS,
    VELO_AST_CALL_BUILTIN_TENSOR_ATAN,
    VELO_AST_CALL_BUILTIN_TENSOR_SINH,
    VELO_AST_CALL_BUILTIN_TENSOR_COSH,
    VELO_AST_CALL_BUILTIN_TENSOR_FLOOR,
    VELO_AST_CALL_BUILTIN_TENSOR_CEIL,
    VELO_AST_CALL_BUILTIN_TENSOR_TRUNC,
    /** `t.rsqrt()` / `t.square()` / `t.sign()` / `t.round()` / `t.silu()` /
       `t.softplus()` -- more rows of the elementwise unary family (one
       receiver, no arguments, float storage). */
    VELO_AST_CALL_BUILTIN_TENSOR_RSQRT,
    VELO_AST_CALL_BUILTIN_TENSOR_SQUARE,
    VELO_AST_CALL_BUILTIN_TENSOR_SIGN,
    VELO_AST_CALL_BUILTIN_TENSOR_ROUND,
    VELO_AST_CALL_BUILTIN_TENSOR_SILU,
    VELO_AST_CALL_BUILTIN_TENSOR_SOFTPLUS,
    /** `t.maximum(u)` / `t.minimum(u)` — the elementwise larger / smaller of
       the receiver and one operand (a tensor, or a number), a NEW tensor of
       the receiver's format; a NaN propagates. The operand shape rule is
       `+`'s, the kernel is `velo_tensor_binop` with `VELO_TENSOR_OP_MAX` /
       `_MIN`. */
    VELO_AST_CALL_BUILTIN_TENSOR_MAXIMUM,
    VELO_AST_CALL_BUILTIN_TENSOR_MINIMUM
} velo_ast_call_kind_t;

#endif /* VELO_LANG_AST_CALL_KIND_H */
