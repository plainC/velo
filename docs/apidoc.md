<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# API document (Doxygen)

The reference to READ is the generated Markdown under [`docs/api/`](api/README.md):
one page per standard-library module and one per public C header, written by
`tools/docgen/api.sh` from the same sources and kept fresh by the
`docgen_fresh` gate (`sh tools/check_docgen_fresh.sh --fix --velo <velo>`
rewrites it). This page is about the Doxygen HTML build, which stays a build
artifact.

Gitea #54 slice (b). One [Doxygen](https://www.doxygen.nl/) build, from the
repo-root `Doxyfile`, covers **two** input sets and joins them into one
browsable tree:

- `include/velo/**` — the C runtime's own existing doxygen comments
  (`/** @brief ... */` etc.), parsed natively. These were already written and
  simply never rendered anywhere until now.
- `src/velo/lang/stdlib/*.velo` — the `domain.velo` standard library. It
  carries no doxygen syntax at all; every public declaration's docstring or
  hoisted `#` comment is enforced by the `api_documented` ctest gate
  (`tools/check_api_documented.sh`, gitea #54 slice a), written for a human
  reading velo source, not for doxygen. The Doxyfile's `EXTENSION_MAPPING`
  tells doxygen to parse a `.velo` file as **Python** (`domain.velo` was
  modeled on Python's shape, so this is nearly free), and `FILTER_PATTERNS`
  runs each one through `tools/velodoc_filter.sh` first to paper over the
  handful of remaining syntax differences. See that filter's header comment
  (`tools/velodoc_filter.awk`) for the full account of what it rewrites and
  why, including the one silent failure mode a census run found: doxygen's
  Python parser drops a **whole file**, with no warning, if a doxygen-style
  `##` comment sits above the module's docstring — which is why the filter
  promotes only the exact comment slice (a)'s gate already recognises as
  documentation (an `@extern`/`@native`/`const` row's directly-adjacent `#`
  comment), never a section banner.

Two input sets sharing one build, not two separate builds, because there is
nothing to keep apart: a reader of "the Velo API" wants both the embeddable C
runtime and the language's standard library, and doxygen already tells them
apart by namespace (`velo_*` structs/functions vs. a `math`/`random`/...
Python-style namespace per stdlib module) with no extra configuration.

## Building it

```sh
doxygen Doxyfile
```

from the repo root (the Doxyfile's `INPUT` and `FILTER_PATTERNS` paths are
relative to the current directory doxygen was invoked from). Output goes to
`build/apidoc/html/index.html` — never checked in; `.gitignore`'s `build/`
entry already covers it, and `tools/gen_api_doc.sh` runs the exact same
command against whichever build directory a caller names (`ctest`'s
`api_doc_build` case, below, points it at the CMake build dir in use).

Open `build/apidoc/html/index.html` in a browser to view it.

## The optional ctest rungs

Like the `build-asan`/`build-tsan` compile gates, the doc build is **never a
hard ladder dependency** — Doxygen is not assumed to be installed:

- **`api_doc_build`** (`tools/gen_api_doc.sh`) builds the real doc into
  `<build-dir>/apidoc`. Skips loudly-but-harmlessly (`SKIP_RETURN_CODE 77`)
  without a `doxygen` binary. Fails loudly (exit 1) if doxygen itself errors,
  or — doxygen is lenient almost to a fault; a missing/renamed `INPUT`
  directory is only a *warning* and doxygen still exits 0 with a valid empty
  doc, measured directly — if the generated tree is missing a page from
  either input set (`namespacemath.html` for the stdlib side,
  `structvelo__engine.html` for the C side).
- **`api_doc_tooling`** (`tools/api_doc_selftest.sh`) is its self-test, on
  the `api_documented_tooling` pattern: a doc pipeline that always
  "succeeds" proves nothing. It runs the real filter+doxygen pipeline over a
  throwaway corpus under `mktemp` and asserts the generated HTML contains a
  known docstring's text for one row per mechanism class the filter has to
  get right — an `@extern` row's hoisted comment, a bodied task's own
  docstring, a struct's docstring — then the mandatory teeth proof: drop the
  extern row's comment and the same text must vanish from a fresh run of the
  same pipeline. Skips 77 without doxygen, same as its sibling above.

## What is (and isn't) covered

`WARN_IF_UNDOCUMENTED = NO`: doxygen's own finer-grained nag (an
undocumented struct *field*, an enum *value*, a private `_x` declaration) is
not this document's contract — `check_api_documented.sh` already enforces
the real one (every **public**, **top-level** stdlib declaration). A census
run over the newly-filtered STDLIB side produced zero doxygen warnings
outside exactly those two categories. `include/velo`'s pre-existing doxygen
comments are a different story: this pipeline is the first thing ever to
run doxygen over them, and that first run measured ~314 unrelated warnings
already sitting in them (unresolved `\ref` targets, informal `@io`/`@tag`/
`@license` markers, undocumented parameters) — pre-existing debt now
finally visible, tracked as follow-up cleanup work, not part of this
slice's contract and not noise the filter introduced.

No graphviz dependency (`HAVE_DOT = NO`): class/collaboration graphs are a
`HAVE_DOT = YES` follow-up, not required to make the API browsable for a
first version.

A construct doxygen's Python mode still cannot parse after the filter's
rewrites (none exist in the stdlib today — see `velodoc_filter.awk`'s header
for the current list of handled and NOT-yet-handled shapes) makes only that
one declaration invisible to the generated doc, the same failure shape as a
codegen gate's decline: safe, and visibly incomplete rather than silently
wrong.
