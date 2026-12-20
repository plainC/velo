/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_ops_containers.spec
 * @brief VM opcode family "containers": Container construction and the list/str/bytes/dict conversions (also MAKE_CHAN, which builds a channel).
 *
 * An X-macro table (see vm_ops.spec for the row format and the fixed family
 * order that fixes the opcode NUMBERS). Contains nothing but VELO_OP(...) rows
 * and the comments that document them.
 */

/* arg=N; pop N elems -> push a list.      (N -> 1) */
VELO_OP(MAKE_LIST, VAR, 1, COUNT, "arg=N; pop N elems -> push a list.")

/* arg=VELO_TUPLE_ARG(offset, N); pop N elems -> push a HETEROGENEOUS tuple
 * whose position i is stored by the chunk's tuple_kinds[offset + i] (gitea
 * #412 S3b; the tuple borrows the descriptor).      (N -> 1) */
VELO_OP(MAKE_TUPLE, VAR, 1, PACKED, "arg=(offset, N); pop N elems -> push a heterogeneous tuple stamped per position.")

/* pop a str -> push a list[char] of its Unicode code
 * points (`s.chars()`). arg=0: a compile-VALIDATED
 * literal receiver — faults only on OOM. arg=1: UNION
 * mode (a runtime receiver, `List[char] ! ValueError`)
 * — malformed UTF-8 pushes the ValueError VALUE {text:
 * the input, code: producer-defined} built against
 * chunk->eu_valueerror instead of faulting. (1 -> 1) */
VELO_OP(CHARS, 1, 1, FLAG, "pop a str -> push a list[char] of its Unicode code points (`s.chars()`). arg=0: a ...")

/* The `bytes` conversions (gitea #356 S3, docs/bytes-design.md §5). */
/* pop a List[int] -> push a bytes holding one
 * byte per element (`bytes(xs)`). An element
 * outside 0..255 is a runtime error `bytes()
 * needs byte values 0..255` (DEC-B-12, chr()'s
 * posture). (1 -> 1) */
VELO_OP(BYTES_FROM_LIST, 1, 1, NONE, "pop a List[int] -> push a bytes holding one byte per element (`bytes(xs)`).")

/* pop a bytes -> push the str of two lowercase
 * hex digits per byte (`b.hex()`, DEC-B-8). Never
 * faults. (1 -> 1) */
VELO_OP(BYTES_HEX, 1, 1, NONE, "pop a bytes -> push the str of two lowercase hex digits per byte (`b.hex()`, DEC-B-8).")

/* `b.decode()`: validate TOS (a bytes) as UTF-8
 * through utf8.h's one velo_utf8_validate and
 * leave it in place as the str (the identity —
 * one representation). arg=0: a compile-VALIDATED
 * literal receiver (cannot fail). arg=1: UNION
 * mode (a runtime receiver, `str ! ValueError`) —
 * ill-formed input pushes the ValueError VALUE
 * {text: "invalid UTF-8", code: the byte offset
 * of the first ill-formed sequence} built against
 * chunk->eu_valueerror (DEC-B-6). (1 -> 1) */
VELO_OP(DECODE_UTF8, 1, 1, FLAG, "`b.decode()`: validate TOS (a bytes) as UTF-8 through utf8.h's one velo_utf8_validate and leave ...")

/* pop a list -> push its last element, shrinking it
 * (a runtime error on an empty list). */
VELO_OP(LIST_POP, 1, 1, NONE, "pop a list -> push its last element, shrinking it (a runtime error on an empty list).")
VELO_OP(LIST_POP_AT, 2, 1, NONE, "`xs.pop(i)`: pop list, index -> push the element at i (a negative i counts from the end), the later ones moving down (a runtime error when i misses).")
VELO_OP(LIST_CONCAT, 2, 1, NONE, "`xs + ys`: list a, list b -> a NEW list of a's elements then b's (shallow; neither operand changes).")
VELO_OP(LIST_REPEAT, 2, 1, FLAG, "`xs * n`: list a, int n -> a NEW list of a repeated n times (empty for n <= 0); arg=1: written `n * xs` (list on top, count below).")

/* pop sep, pop s -> push a list[str] (`s.split(sep)`,
 * gitea #55 S2). An empty sep is a runtime error (first-wins
 * fault); consecutive/leading/trailing separators yield
 * empty elements (Python semantics). (2 -> 1) */
VELO_OP(SPLIT, VAR, 1, FLAG, "pop sep, pop s -> push a list[str] (`s.split(sep)`); arg bit 1: a maxsplit int sits above sep, bit 0: split from the right (`s.rsplit`).")

/* pop a str -> push a list[str] split on \n,
 * \r\n and a lone \r (`s.splitlines()`); no trailing
 * empty element after a final newline. Never faults.
 * (1 -> 1) */
VELO_OP(SPLITLINES, 1, 1, NONE, "pop a str -> push a list[str] split on \\n, \\r\\n and a lone \\r (`s.splitlines()`); no trailing ...")

/* Dict view methods. DICT_VIEW pops a dict and pushes a list of its keys
 * (arg 0) or values (arg 1) in insertion order. DICT_GET pops default, key,
 * dict and pushes the value at key, or default when absent (no fault). */
/* arg=0 keys / 1 values (`d.keys()`/`d.values()`).
 * (1 -> 1) */
VELO_OP(DICT_VIEW, 1, 1, FLAG, "arg=0 keys / 1 values (`d.keys()`/`d.values()`).")

/* `d.get(k, default)` -> value-or-default. (3 -> 1) */
VELO_OP(DICT_GET, 3, 1, KIND, "`d.get(k, default)` -> value-or-default.")
VELO_OP(DICT_SETDEFAULT, 3, 1, KIND, "`d.setdefault(k, v)` -> the value at k, after storing v when k is absent.")

/* `del d[k]`: pop key, pop dict; remove the entry (a missing key faults
 * "key not found", as `d[k]` does). (2 -> 0) */
VELO_OP(DICT_DEL, 2, 0, NONE, "`del d[k]`: pop key, dict; remove the entry (a missing key faults).")
VELO_OP(DICT_POP, 2, 1, KIND, "`d.pop(k)`: pop key, dict -> push the value at k, the entry removed (a missing key faults as `d[k]` does).")
VELO_OP(DICT_POP_OR, 3, 1, KIND, "`d.pop(k, default)`: pop default, key, dict -> push the removed value, or the default when k is absent.")
VELO_OP(DICT_POPITEM, 1, 1, PACKED, "arg=(offset, 2); `d.popitem()`: pop a dict -> push its last entry (insertion order) as a (key, value) tuple, the entry removed (an empty dict faults).")
VELO_OP(SET_POP, 1, 1, KIND, "`s.pop()`: pop a set -> push its last element (insertion order), removed (an empty set faults).")

/* `x.copy()` (gitea #808): pop a list / dict / set / struct / sum /
 * protocol / array and push its SHALLOW copy -- a new top-level object in the
 * current task's pools whose members are shared with the original. The arg is
 * the receiver's static slot kind (the value's width: a sum / protocol is a
 * two-slot cell); the pushed kind is the same. A None receiver copies to
 * itself. OOM faults. (1 -> 1) */
VELO_OP(COPY, 1, 1, KIND, "arg=the receiver's static kind; `x.copy()`: pop a container/struct/sum/protocol/array -> push its SHALLOW copy.")

/* `x.deepcopy()` (gitea #809): pop a list / dict / set / tuple / struct /
 * sum / protocol / array and push its DEEP copy, minted in the current task's
 * pools by the task-crossing copier (lang_value_deepcopy) under a FRESH seen
 * map: every mutable member re-minted, a value reached twice copied once, a
 * cycle resolved to its copy, a Chan / future shared. The arg is
 * VELO_DEEPCOPY_ARG: the print_types offset of the receiver's full static
 * type (the copier dispatches on it), and whether this is a spawn argument's
 * early copy; the pushed kind is that type's slot kind. A File /
 * Socket behind a protocol value faults (the checker refuses every other
 * depth); OOM faults. (1 -> 1) */
VELO_OP(DEEPCOPY, 1, 1, INDEX, "arg=VELO_DEEPCOPY_ARG(print_types offset of the receiver's type, a spawn argument's copy); `x.deepcopy()`: pop a value -> push its DEEP copy.")

/* arg=VELO_DICT_ARG(N pairs, key kind, value kind) (bytecode.h); pop 2N
 * (k0,v0,…) -> push a dict. (2N -> 1) */
VELO_OP(MAKE_DICT, VAR, 1, PACKED, "arg=VELO_DICT_ARG(N pairs, key kind, value kind); pop 2N (k0,v0,...) -> push a dict.")

/* arg=N; pop N elems -> push a set (`{e,…}`, `set()`).
 * (N -> 1) */
VELO_OP(MAKE_SET, VAR, 1, PACKED, "arg=N; pop N elems -> push a set (`{e,...}`, `set()`).")

/* pop a list -> push a set of its elements
 * (`set(xs)`).                          (1 -> 1) */
VELO_OP(SET_FROM_LIST, 1, 1, PACKED, "pop a list -> push a set of its elements (`set(xs)`).")

/* push a fresh channel (`Chan()`).          (0 -> 1)
 */
VELO_OP(MAKE_CHAN, VAR, 1, COUNT, "arg=capacity (0 = unbounded; `Chan(cap=N)`, VELO_CHAN_CAP_ON_STACK = pop it); push a fresh channel (`Chan()`).")

/* arg=argc (1..3), | VELO_MAKE_RANGE_LOOP for a `for`
 * header's own call (bytecode.h); pop argc ints -> push
 * a lazy range (`range(stop)`/`(start,stop)`/`(…,step)`).
 * (argc -> 1)
 */
VELO_OP(MAKE_RANGE, VAR, 1, PACKED, "arg=argc (1..3) | VELO_MAKE_RANGE_LOOP; pop argc ints -> push a lazy range (`range(stop)`/`(start,stop)`/`(...,step)`).")

/* The shared collections (velo/lang/shared_coll.h): thin calls, one per
 * operation, reading the static kind the checker recorded (never a value
 * tag). A key or a value is one bare 8-byte slot word (an int-like key, a
 * str key's body pointer, a scalar value). Arms in vm_ops_shared.inc. */
/* arg=VELO_SHARED_NEW_ARG(is_set, keys, values) (bytecode.h): push a new empty
 * shared Dict or shared Set owned by the run's channel pool. (0 -> 1) */
VELO_OP(SHARED_NEW, 0, 1, PACKED, "arg=(is_set, keys, values); push a new empty shared collection.")

/* pop a Dict -> push a new shared Dict holding its entries
 * (`shared Dict[K, V](d)`); arg=VELO_SHARED_NEW_ARG(0, keys, values). (1 -> 1) */
VELO_OP(SHARED_OF, 1, 1, PACKED, "arg=(0, keys, values); pop a Dict -> push a new shared Dict of its entries (`shared Dict[K, V](d)`).")

/* `d[k]`: pop key, handle -> push the value (arg = its kind; a str value is
 * copied into the run's string pool); a missing key faults "key not
 * found". (2 -> 1) */
VELO_OP(SHARED_GET, 2, 1, KIND, "`d[k]` on a shared Dict: pop key, handle -> push the value (a missing key faults).")

/* `d.get(k, dflt)`: pop default, key, handle -> push the value or the
 * default. (3 -> 1) */
VELO_OP(SHARED_GET_OR, 3, 1, KIND, "`d.get(k, dflt)` on a shared Dict: pop default, key, handle -> push value-or-default.")
VELO_OP(SHARED_SETDEFAULT, 3, 1, KIND, "`d.setdefault(k, v)` on a shared Dict: pop value, key, handle -> push the key's value after one get-or-insert commit.")

/* `k in d` / `x in s`: pop key, handle -> push a bool. (2 -> 1) */
VELO_OP(SHARED_HAS, 2, 1, NONE, "`k in d` / `x in s` on a shared collection: pop key, handle -> push a bool.")

/* `v in xs` on a shared List: search one snapshot in place, stopping at the
 * first match. arg=velo_lang_shared_needle_t. (2 -> 1) */
VELO_OP(SHARED_LIST_HAS, 2, 1, FLAG, "`v in xs` on a shared List: pop the needle, the handle -> push a bool, comparing one snapshot in place with an early stop (arg: how the elements compare: 0 word, 1 float, 2 str).")

/* `xs[a:b]` on a shared List: pop the stop and start bounds that arg names,
 * the handle -> push a plain List of the window of one snapshot. arg=
 * VELO_SHARED_SLICE_ARG (bytecode.h). (VAR -> 1) */
VELO_OP(SHARED_LIST_SLICE, VAR, 1, PACKED, "`xs[a:b]` on a shared List: pop the named bounds (start, stop) and the handle -> push a plain List of that window of one snapshot (arg: which bounds, the element kind).")

/* `len(d)` / `len(s)`: pop handle -> push an int. (1 -> 1) */
VELO_OP(SHARED_LEN, 1, 1, NONE, "`len(x)` on a shared collection: pop handle -> push an int.")

/* A shared List (shared_coll.h, a dense trie): arg=velo_lang_shared_values_t
 * (bytecode.h's NEW value field) for the new handle, the element's kind for
 * a read; each fault is List's own. */
VELO_OP(SHARED_LIST_NEW, 0, 1, PACKED, "arg=values; push a new empty shared List.")
VELO_OP(SHARED_LIST_GET, 2, 1, KIND, "`xs[i]` on a shared List: pop index, handle -> push the element (out of range faults).")
VELO_OP(SHARED_LIST_SET, 3, 0, NONE, "`xs[i] = v` on a shared List: pop value, index, handle; one commit (out of range faults).")
VELO_OP(SHARED_LIST_APPEND, 2, 0, NONE, "`xs.append(v)` on a shared List: pop value, handle; one commit.")
VELO_OP(SHARED_LIST_POP, 1, 1, KIND, "`xs.pop()` on a shared List: pop handle -> push the removed last element (empty faults).")

/* `d[k] = v`: pop value, key, handle; one acked commit. (3 -> 0) */
VELO_OP(SHARED_STORE, 3, 0, NONE, "`d[k] = v` on a shared Dict: pop value, key, handle; one commit.")

/* `s.add(x)`: pop element, handle. (2 -> 0) */
VELO_OP(SHARED_ADD, 2, 0, NONE, "`s.add(x)` on a shared Set: pop element, handle.")

/* arg=0 `del d[k]` / 1 `s.remove(x)`: pop key, handle; a miss faults as the
 * Dict / Set form does. (2 -> 0) */
VELO_OP(SHARED_REMOVE, 2, 0, FLAG, "arg=0 `del d[k]` / 1 `s.remove(x)`: pop key, handle; a missing key faults.")

/* `d[k] op= v` / `xs[i] op= v`: pop operand, key, handle; ONE atomic
 * read-modify-write. arg=VELO_SHARED_UPDATE_ARG(op, is_float, is_list)
 * (bytecode.h). (3 -> 0) */
VELO_OP(SHARED_UPDATE, 3, 0, PACKED, "arg=(op, is_float, is_list); `d[k] op= v` / `xs[i] op= v` on a shared Dict / List: pop operand, key, handle; one atomic read-modify-write.")

/* A bulk op on a shared handle with a plain source: pop the source (a Set, a
 * List, a Dict or a List of (key, value) tuples), the handle; ONE commit
 * (a shared List's `extend` appends the List's elements as one run).
 * arg=VELO_SHARED_BULK_ARG(op, source, key_kind, value_kind) (bytecode.h). (2 -> 0) */
VELO_OP(SHARED_BULK, 2, 0, PACKED, "arg=(op, source, key kind, value kind); `s |= t` / `s -= t` / `s &= t` / `d.update(o)` / `xs.extend(ys)` on a shared handle: pop source, handle; one commit.")

/* `copy(h)`: pop a shared handle, push a new plain Set or Dict of ONE
 * snapshot of its entries (velo_lang_shared_walk).
 * arg=VELO_SHARED_COPY_ARG(is_set, key_kind, value_kind) (bytecode.h). (1 -> 1) */
VELO_OP(SHARED_COPY, 1, 1, PACKED, "arg=(is_set, key kind, value kind, is_list); pop a shared handle -> push a plain Set / Dict / List of one snapshot of its entries (`h.copy()`, a shared operand read whole).")

/* `with d.transaction():` (docs/shared-collections-transactions.md §4): pop
 * the handle and open the thread's transaction on it (a re-run re-opens the
 * one a conflicting commit left). Until the commit or the abort, the SHARED_*
 * opcodes on that collection read its snapshot and buffer its writes.
 * (1 -> 0) */
VELO_OP(TXN_BEGIN, 1, 0, NONE, "pop a shared handle; open (or re-open, on a re-run) the thread's transaction on it.")

/* Commit the open transaction: push True when it published, False when a key
 * it read changed (the following JUMP_IF_FALSE_BOOL re-runs the body).
 * (0 -> 1) */
VELO_OP(TXN_COMMIT, 0, 1, NONE, "commit the open transaction -> push True (published) or False (re-run the body).")

/* Abort the thread's transaction, if any: the ABORT obligation of a `!` /
 * `fail` / fault leaving a transaction body. (0 -> 0) */
VELO_OP(TXN_ABORT, 0, 0, NONE, "discard the thread's transaction and release its commit gate (a no-op when none).")

/* `served Dict[K, V]()` / `{}` in a served slot: push a new handle whose
 * owner task is queued on this scheduler (velo_lang_served_new).
 * arg=VELO_SHARED_NEW_ARG(0, keys, values). (0 -> 1) */
VELO_OP(SERVED_NEW, 0, 1, PACKED, "arg=(0, keys, values); push a new served Dict, its owner task started.")

/* `served Dict[K, V](d)`: pop a Dict, push a new served Dict seeded with a
 * copy of its entries. arg as SERVED_NEW. (1 -> 1) */
VELO_OP(SERVED_OF, 1, 1, PACKED, "arg=(0, keys, values); pop a Dict -> push a new served Dict seeded with its entries.")

/* One op on a served Dict: PEEK the handle, the key (every op but LEN) and
 * the value (SET, GET_OR, UPDATE); post the request once, park on its
 * future (vm->served the phase), then pop them and push the answer: the
 * value (GET, GET_OR), a bool (HAS), an int (LEN) or None.
 * arg=VELO_SERVED_ARG(op, aug, is_float, kind) (bytecode.h). (VAR -> 1) */
VELO_OP(SERVED, VAR, 1, PACKED, "arg=(op, aug, is_float, result kind); one served Dict op: post a request, park on its reply, pop the operands, push the answer.")
