<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# `domain.velo` — language reference: index

The reference is split into chapters, in reading order; each is one file in this directory, and the text is the one document that used to be this README, unchanged. `Ctrl-F` over the directory finds a section by name. The whole library and C API reference is generated: [`docs/api/`](../api/README.md); every command-line option is in [`docs/cli.md`](../cli.md).

| Chapter | Starts with | Lines |
|---|---|---|
| [ref-01-domain-velo-the-domain-language-back](ref-01-domain-velo-the-domain-language-back.md) | domain.velo — the domain language (backlog #13) | 382 |
| [ref-02-diagnostics-error-warning-note](ref-02-diagnostics-error-warning-note.md) | Diagnostics: error, warning, note | 315 |
| [ref-03-naming-rules-frozen-docs-lang-naming](ref-03-naming-rules-frozen-docs-lang-naming.md) | Naming rules (FROZEN — docs/lang/naming.md) | 318 |
| [ref-04-local-bindings-must-be-definitely-as](ref-04-local-bindings-must-be-definitely-as.md) | Local bindings must be definitely assigned | 356 |
| [ref-05-arrayt-dense-numeric-storage-unboxed](ref-05-arrayt-dense-numeric-storage-unboxed.md) | Array[T] — dense numeric storage, unboxed | 706 |
| [ref-06-parallel-loops-parallel-for-the-no-c](ref-06-parallel-loops-parallel-for-the-no-c.md) | Parallel loops: parallel for — the no-copy tensor/array builder | 768 |
| [ref-07-the-meta-layer-compile-time](ref-07-the-meta-layer-compile-time.md) | The meta layer: @ = compile time | 940 |
| [ref-08-deriveiter-a-derived-traversal](ref-08-deriveiter-a-derived-traversal.md) | @derive[iter] — a derived traversal | 919 |
| [ref-09-id-object-identity](ref-09-id-object-identity.md) | id() — object identity | 962 |
| [ref-10-what-may-cross-the-boundary](ref-10-what-may-cross-the-boundary.md) | What may cross the boundary | 506 |
| [ref-11-where-it-s-going-the-vision-condense](ref-11-where-it-s-going-the-vision-condense.md) | Where it's going (the vision, condensed) | 1169 |
| [ref-12-the-standard-library-caching-a-rendered-pag](ref-12-the-standard-library-caching-a-rendered-pag.md) | The standard library (cont.): Caching a rendered page | 1054 |
| [ref-13-the-standard-library-str-the-stringificatio](ref-13-the-standard-library-str-the-stringificatio.md) | The standard library (cont.): __str__ — the stringification interface | 1085 |
| [ref-14-the-standard-library-cancel-d-cooperatively](ref-14-the-standard-library-cancel-d-cooperatively.md) | The standard library (cont.): cancel d cooperatively terminates the block's OUTSTANDING children | 935 |
| [ref-15-symbolic-dimensions](ref-15-symbolic-dimensions.md) | Symbolic dimensions | 1075 |
| [ref-16-symbolic-dimensions-sock-fd-is-gone](ref-16-symbolic-dimensions-sock-fd-is-gone.md) | Symbolic dimensions (cont.): sock_fd IS GONE (gitea #127) | 1079 |
| [ref-17-per-task-streams-and-p-output-print](ref-17-per-task-streams-and-p-output-print.md) | Per-task streams and pipes (cont.): Output (print) | 401 |
| [ref-18-architecture](ref-18-architecture.md) | Architecture | 307 |
| [ref-19-conflicts-deferrals-noted-from-the-s](ref-19-conflicts-deferrals-noted-from-the-s.md) | Conflicts / deferrals noted from the source docs | 22 |

Other documents in this directory: [`naming.md`](naming.md) (the frozen naming rules), [`chart.md`](chart.md) (the `chart` SVG chart module), [`color.md`](color.md) (the `color` sRGB colour module), [`csv.md`](csv.md) (the `csv` reader and writer), [`image.md`](image.md) (the `image` raster module), [`css.md`](css.md) (the `css` stylesheet module), [`svg.md`](svg.md) (the `svg` drawing module), [`safetensors.md`](safetensors.md) (the `safetensors` weight-file module), [`supervise.md`](supervise.md) (the `supervise` supervision-tree module), [`zlib.md`](zlib.md) (the `zlib` compression module and the `gzip` streams over it), [`sodium.md`](sodium.md) (the `sodium` cryptography module and `secrets`' tokens), [`time.md`](time.md) (the `time` module: `time.sleep`), [`periodic.md`](periodic.md) (the `periodic` module: `every`, periodic work as a `for` loop), [`error-model.md`](error-model.md), [`../security-hashing.md`](../security-hashing.md) (how dicts and sets resist chosen colliding keys: `--hash`, `--hash-seed`), [`../hardening.md`](../hardening.md) (the denial-of-service defaults, their exceptions, and the settings for a hardened or a closed, fastest deployment), [`execution-order.md`](execution-order.md), [`comparison.md`](comparison.md), [`erlang.md`](erlang.md).
