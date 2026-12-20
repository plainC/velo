<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->

# `tools/c_query.py`: asking the C

[docs/compiler-queries.md](../compiler-queries.md) answers about `.velo`; nothing
in the `velo` binary answers about the repo's own C, and it should not, since
only this repo can use that. `tools/c_query.py` does: a median function here is
700 characters, and a grep plus a window around the hit reads several times that.

```
$ tools/c_query.py slice velo_lang_exit_plan_find
$ tools/c_query.py callers cg_plan_of
$ tools/c_query.py callees cg_gate_plan_exit
$ tools/c_query.py outline src/velo/lang/exit_plan.c
$ tools/c_query.py find '^native_.*_ok$' --limit 10
```

| Command | Answers |
|---|---|
| `outline <file>...` | Each function's signature, line span and doc sentence, the prototypes of a header, and the types. No bodies |
| `find <regex>` | The functions and types whose name matches, with spans |
| `slice <name>` | One function, type, typedef or macro, verbatim with its comment. A function over 300 lines prints its signature and its `case` labels; `--all` prints the body |
| `callers <name>` | Each site, `<file>:<line>:<col> <enclosing> <kind>`. `--source` adds the line |
| `callees <name>` | What a function calls, with signatures, by first call |

`find` and `callers` take `--count`; `find`, `callers` and `callees` take
`--limit N`, as the velo queries do. `<name>` is `<file>:<name>` when two statics
share a name; an ambiguous one is refused and the refusal lists the files.

## Where an answer comes from

gcc's `-fcallgraph-info`, run over `build/compile_commands.json`, decides which
functions exist, where they are and who calls whom, macro expansions included,
with statics kept apart. The tool's own reading of the source follows the
compiler's location and rests on `.clang-format`: a body ends at the first `}` in
column 0, and a return type sits on the lines above the name.

The gcc is `$VELO_GCC` when set; else `gcc`, or where that writes no call graph
(on macOS `gcc` is Apple clang) the newest `gcc-<N>` on the PATH (Homebrew's
`gcc-16`). It compiles the database's flags, which on macOS are Apple clang's.

A unit the database names under a `build*` dir is indexed only when it is
generated (`*.gen.c`: the shell and command modules, whose source lives there):
they include the runtime `cg*.h` headers no hand-written unit reaches, so
dropping them raises the "not indexed" header count. The build dir must lie
inside `--root`. `selfcheck --list-missing` prints each unindexed header
definition; `--emitted-only <header>` (root-relative, repeatable) leaves out
a header only generated C calls into: the gate lists `cgarray.h`,
`cgserved.h`, `cgshared.h` and `cgtls.h`, and every other header is held to
zero.

A `call` is an edge the compiler saw. A `ref` is every other spelling of the name
outside comments and literals: a table row, a macro body, an `#if` arm this
configuration does not compile. Without refs, a function reached only through a
table would read as having no callers. A static of a `.c` file is searched for in
its unit and the `.inc` files that unit includes. Checked-in generated C is
compiled but not searched for refs, and `tests/`, `tools/`, `bench/` and
`examples/` are outside the index: a function only a test uses shows no site.

The compiled configuration is the one in the compile database; a file compiled
twice counts its first entry. Not indexed, so refused by name, with their calls
still showing as refs: a function in a dead `#if` arm, one in a header no
compiled file includes, and an `always_inline` function, which leaves no node.
`outline` of a `.c` outside the index says `not compiled:` and exits 3. Types and
macros are found by their shape in column 0, which only the format guarantees.
They print whole, however long; a forward typedef prints the struct it names.

## Status and the cache

| Status | Meaning |
|---|---|
| 0 | Answered |
| 3 | Answered, without the units a `not indexed:` line counts: they do not compile |
| 1 | No answer, one line on stderr |
| 2 | Bad usage |
| 77 | No index here: no gcc 10 or later, or no compile database. Use grep |

The index lives in `build/c_query/` and is stamped with the path, mtime and size
of every source file, so any edit rebuilds it: a few seconds, four compiles at a
time. A timed-out compile is not cached. The tool takes `--root`, `--db` and `--cache`.

## Pins

`tools/c_query_gate.sh`, two ctest cases that skip 77 when the tool cannot run.
`c_query_goldens` compares each row of `tests/c_query_cases/rows.tsv` with its
golden from two cwds, then proves the cache follows an edit and that no gcc, no
database and a malformed one are each a 77; a header only a `build/` generated
unit includes is indexed, a header no unit includes fails `selfcheck`, and two
overlapping functions pass in a `skip` directory and fail outside one. The skip is the gate's own probe of
gcc, so a tool that stops compiling fails. `c_query_sweep` builds a fresh index of
the real tree: `selfcheck` holds every function's span to the source, no two spans
overlap (vendored code, the `skip` rows of `tools/check_spdx.areas`, keeps its own
layout and is indexed but not held to these), and every column-0 definition under `src/velo/lang` is indexed, within
absolute ceilings for platform arms and unincluded headers (zero, past the
gate's emitted-only list); every compiler file
outlines; two fresh indexes answer in the same bytes.

There is no gate-rule table: `--why-not-native` already names the rule and its
gate.
