# Cross-module protocol dispatch (multi-file)

Two sibling modules each declare a `protocol Shape`, and an app dispatches
through both. Per-module name mangling (backlog #26) keeps the two dynamic-
dispatch helpers apart in the generated C.

```sh
velo examples/imports_dispatch/app.velo   # -> 17
```

## Files

- **`app.velo`** — the entry point. Imports `alpha_area`/`beta_area` and sums
  them (`9 + 8 = 17`), each dispatched through its own module's `Shape`.
- **`alpha.velo`** — `protocol Shape` + `Square` (`area = side * side`).
- **`beta.velo`** — a *different* `protocol Shape` + `Circle` (`area = r * 2`).

## Why it exists

It is a codegen-parity fixture for a collision that shipped as a review Blocker:
the C backend emits one dynamic-dispatch helper per `(protocol, method)`, and
before #26 that was `velo_dispatch_Shape_area` for **both** modules' `Shape` —
`--emit-c` exited 0 and the emitted C failed to compile with a redefinition,
while the VM ran correctly. The helpers now carry the declaring module
(`velo_dispatch_alpha___M___Shape_area`), so the two are distinct.

It has teeth two ways: drop the module from the dispatch name and the generated
C stops compiling (a redefinition); dispatch to the wrong module's `area` and
the answer moves (the two `area`s compute differently). The parity suite
compiles this program and diffs its output against the VM, so neither failure
can return silently.
