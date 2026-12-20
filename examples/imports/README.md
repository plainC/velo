# Imports example (multi-file)

Demonstrates `from <module> import <names>` — pulling declarations from another
file.

```sh
velo examples/imports/imports.velo   # -> 53
```

## Files

- **`imports.velo`** — the runnable entry point. Its `main` reaches one of every
  shape the module exports: two tasks (`25 + 20 = 45`), a struct and its ctor,
  a method (`+7 = 52`), an enum member (`+1 = 53`), and a generic.
- **`geometry.velo`** — an imported helper *module*: a task, a `const`, an
  `enum`, a `struct` with methods, and a generic. It is **not** a standalone
  example.

## Why the module exports one of everything

An import crosses a module boundary, and per-module namespaces (backlog #26) put
the declaring module into each generated C name — `velo_user_geometry___Point`,
`velo_user_geometry___Quadrant_UPPER_RIGHT`, `velo_new_geometry___Point`. This
is the only codegen-parity target that crosses that boundary, so it is the only
place that check can happen. A fixture of plain `int` tasks emits identical C
whether or not the module's name reaches its symbols — which is how an imported
enum member came to emit one spelling where it was defined and another where it
was read, with every test passing.

## Why this lives in a subdirectory, not in `examples/`

The loader resolves a module by **filename, relative to the importing file's
directory** (`from geometry import …` → `geometry.velo` beside `imports.velo`).
Two consequences make `geometry.velo` a poor fit for the top-level `examples/`,
which is reserved for single-file standalones:

1. **It has no `main`.** On its own it isn't runnable — it only supplies tasks to
   an importer.
2. **It is a helper, not a demo.** Its two tasks only make sense as something an
   importer calls, so `examples/` would list it as a standalone that does
   nothing.

Reason 2 used to be a harder one: adding a `main` to `geometry.velo` put two
`main`s on the import graph and the loader rejected the whole program
(*"'main' is defined in more than one module"*). Per-module namespaces
(backlog #26) ended that. A module may now declare its own `main` — it is an
ordinary task that happens to be called `main`, compiled as
`velo_user_geometry___main`, and importing a module is still not a way to run
it. **The entry point is the main module's `main`, and only that one.**

So the whole multi-file demo — the runnable `imports.velo` plus the
`geometry.velo` it imports — is grouped here in its own subdirectory. See the
top-level [`../README.md`](../README.md) for the convention.
