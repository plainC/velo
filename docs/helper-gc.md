<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The helper GC (`--emit-lib` / `--emit-module`)

gitea #1059. Code: `src/velo/lang/section_gc.c` (the scanner and the
collector, `velo/lang/section_gc.h`), `src/velo/lang/codegen_gc.c` (the
emitter's capture and spans), the spans themselves in
`src/velo/lang/codegen_program.c` and `codegen_struct.c`. Pins:
`tests/unit/test_lang_section_gc.c` (the scanner), the strict builds of
`tests/integration/emit_lib/namekit.velo` and
`tests/integration/emit_module/vmulti.velo` (`velo_strict_unit` in
`tests/integration/CMakeLists.txt`).

## The problem

The C backend writes a helper for every type that could need one: each
struct's constructor (`velo_new_<S>`) and deep copy
(`velo_cguser_<S>___I___copy`), each protocol method's dispatch thunk, the sum
copy and dup helpers, the sum-slot cell helpers, a tuple shape's and a function
type's helpers. Whether the unit then calls a given helper depends on choices
spread over the whole emitter (a spawn argument, an await result, a channel
send, a field of another struct's copy, a tag dispatch). A program tolerates
the dead ones (`tools/codegen_parity.cflags` demotes `unused-function`); a
library or module unit is compiled by a host that may make
`-Werror=unused-function` fatal.

Predicting the calls before emission would mean a second walk mirroring every
call site of every family, and a missed site would be a missing definition: C
that does not compile. Two other fixes were tried and dropped in #1051:
`static inline` (clang still warns on an unused one in a `.c` file) and a
per-site maybe-unused marker (the families kept being missed); a unit-wide
`#pragma` then hid the warning instead of the dead code.

## The mechanism

An `--emit-lib` or `--emit-module` unit is written into a capture
(`cg_gc_open`: `open_memstream` on POSIX, a scratch file on Windows, which has
no memory stream) instead of the caller's stream. The emitter marks SPANS of
it: `cg_gc_begin` / `cg_gc_end` around a call, or `cx_gc_begin` /
`cx_gc_end` nodes inside a tree, which run when the tree is written. A span is
a pair of byte offsets kept beside the stream, so no marker is ever in the
text. When the unit is complete, `cg_gc_close` hands the text and the spans to
`velo_lang_section_gc`, which writes the kept text to the caller's stream.

What is wrapped (`codegen_program.c` unless named):

- the sum-slot helpers (`velo_cgproto_cell`, `velo_cgproto_slot_get`), the
  sum copy and dup forward declarations, `velo_cgproto_ident_eq`;
- a function type's and a tuple shape's helpers (`emit_fn_forward_typedefs`
  through `emit_fn_typedefs`), and the nested-container equality helpers;
- the constructors;
- everything from the copy forward declarations through
  `emit_native_proto_shallow`: struct and container-of-struct copies, the
  keyed set and dict-key helpers, the sum copy and dups, the minted copy
  helpers, handle moves;
- the protocol dispatch thunks;
- an `@extern` handle view's read accessors (`codegen_struct.c`).

A family nobody wraps is written as before. An `@extern` handle's type pin
(`velo_cghandle_ptr_<H>`) is a C99 `inline` definition (no `static`, so clang's
`-Wunused-function` has nothing to flag, and no symbol is emitted): nothing
calls it, and it stays in every unit.

## The collector

1. Each span is split into top-level ITEMS by a C tokenizer: an item ends at a
   `;` or a `}` at brace and paren depth 0; a preprocessor line at depth 0 is
   an item of its own.
2. An item is DROPPABLE only when it is a `static` function, definition or
   prototype: shaped `static ... name(...) {` or `static ... name(...);`,
   `static` before the first top-level `(`, no top-level `=` before it (a
   variable's initializer), and `{` or `;` right after the matching `)`. Its
   key is `name`. Everything else is a ROOT: the text outside
   every span, a non-`static` item (an export, a module entry), a type or
   variable declaration, a preprocessor line, and a whole span the splitter
   cannot read as balanced items.
3. Every identifier token of the roots marks its key LIVE; every item of a
   live key is scanned in turn (a worklist), so a kept helper keeps what it
   calls and a dropped one keeps nothing.
4. The text is written with the items of dead keys left out. A prototype and
   its definition share a key, so they stay or go together.

## Why a scan over the emitted text is safe

A C function is reached only through its identifier, so the text names every
reference the compiler will see: no reference can be missed the way a
prediction misses one, whichever emitter wrote it. The scanner never skips a
token C reads as code; it skips only what C does not read as names
(comments, string and char literals, pp-numbers), so a helper named in a
comment or a docstring is not kept by it. A token is matched whole, never by
prefix (`helper` is not `helper2`); two items that shared a name would only
share liveness, which keeps more. (The helper names are injective anyway:
the operation follows `VELO_MANGLE_JOINT_INTERNAL`, which no source name can
spell, so a struct's copy is never another struct's.)

Every error is on the safe side: a key misread, an identifier the scanner
over-counts, a span it cannot split, or a family nobody wrapped all KEEP
text, which at worst is the unused-function warning this removes. Dropping a
helper something calls would need a reference the scan does not see, which
token pasting would be (no emitted helper is reached through `##`).
