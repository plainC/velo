# Velo language examples

Each `.velo` file in this directory is a **standalone, runnable** showcase
program — one language-feature cluster per file, each with a `task main()` that
returns or prints a checkable result. Run any of them directly:

```sh
velo examples/arithmetic.velo        # -> 12
velo examples/pattern_matching.velo  # -> 9246
```

The system-test runner (`tests/system/run_tests.py`) executes each example and
asserts its output, and the C backend compiles most of them to boxing-free
native C:

```sh
velo --emit-c examples/arithmetic.velo   # emits standalone C on the Velo runtime
```

## License

Every example here is licensed under the BSD Zero Clause License (SPDX `0BSD`):
copy any of it into your own program, commercial use included, with no
attribution required. The full text is in [`LICENSE`](LICENSE); each `.velo`
file carries a one-line `SPDX-License-Identifier` header.

## Multi-file examples live in subdirectories

A program that imports another file is **not** a single standalone, so it lives
in its **own subdirectory together with the module(s) it imports**. This is a
property of the loader: `from <module> import …` resolves `<module>.velo`
relative to the *importing file's own directory*, so an imported module has to
sit beside the program that uses it.

Keeping such a helper module directly in `examples/` would misrepresent it as a
standalone example — it has no `main` of its own (and couldn't easily add one: a
second `main` on the import graph is an error). So the rule is:

> **`examples/` holds single-file standalones. Anything that needs to import
> another file goes in its own subdirectory with what it imports.**

See [`imports/`](imports/) for the worked example.
