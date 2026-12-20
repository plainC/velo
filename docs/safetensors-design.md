<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# safetensors: loading and saving model weights (gitea #1707)

Slice 1 of the model-running epic (#1706): read and write the safetensors
format that Hugging Face and PyTorch exchange weights in. The module is
`src/velo/lang/stdlib/safetensors.velo`; the user page is
[`lang/safetensors.md`](lang/safetensors.md). The DREAMST spike (comment on
#1707) proved the shape first; this note records the decisions.

## 1. The format

A file is three parts:

1. 8 bytes: N, the header length, an unsigned little-endian 64-bit integer.
2. N bytes: a UTF-8 JSON object. Each member maps a tensor name to
   `{"dtype": "F32", "shape": [8, 4], "data_offsets": [lo, hi]}`. The
   optional member `__metadata__` maps strings to strings. The reference
   writer pads the header with spaces to a multiple of 8.
3. The data section: each tensor's elements, row-major, little-endian, at
   `[lo, hi)` relative to the start of the section.

Loading the file runs no code, which is why the format replaced pickle.

## 2. Where it lives: a flat `safetensors` module

The issue offered `model` or `model.safetensors`. Neither fits:

- `model.safetensors` would make `model` a package. A package and a module
  with the same name cannot both exist (`X.velo` beside `X/` is a load
  error, DEC-PKG-3), and a package holds modules only (R9). So
  `model.velo`'s classifier and its `.vtm` format would have to move to a
  new name, breaking `import model`, all for a package with one format in
  it. R9 also rules that out ("no single-member package for its own sake").
- Putting it inside `model.velo` mixes two formats with different error
  positions. `ModelError.line` is a line number in a text file, while a
  safetensors error has a byte offset. The module would also grow a second
  unrelated surface.

So `safetensors` is its own flat module (R9: one lowercase word, the
format's own name), with its own `SafetensorsError(msg, pos)`, shaped like
`JsonError` (`pos` is a byte offset). When a second weight format arrives
(GGUF, a later slice of #1706) with the same `load`/`save` shape, R9's
family rule applies: a `weights` package (`weights.safetensors`,
`weights.gguf`) plus a rename row. That decision belongs to that slice.

## 3. Typing a name -> tensor map statically

A file holds tensors of several dtypes and ranks, and both are known only
when the file is read. Velo has no `any`, and boxing is not an option. The
map's value type therefore has to be a closed, static type that still covers
every tensor a file can hold.

**Chosen: a sum of flat tensor kinds.**

```velo
struct FlatF32:
    data: Array[F32]      # the elements, row-major
    shape: List[int]      # the rank is len(shape), a run-time value
# ... FlatF16, FlatBF16, FlatF64, FlatI64 alike
type FlatTensor = FlatF32 | FlatF16 | FlatBF16 | FlatF64 | FlatI64

struct Safetensors:
    tensors: Dict[str, FlatTensor]
    metadata: Dict[str, str]
```

The dtype is static: it is the variant, and a `match` narrows it to a typed
`Array[F32]`. The rank is data (`len(shape)`). Every variant is a concrete
struct, so nothing is boxed. A `Dict` of a sum of structs is the same
pattern `json.Json` already uses, and it lowers natively. Callers that
compute take a Tensor of static rank through `st.matrix(name)` (rank-2 F32)
or `st.vector(name)` (rank-1 F32, the stored Array itself, shared), which
check the rank, the dtype and that the shape holds the data and fail
with a `SafetensorsError` on a mismatch.

Alternatives, and why each is not the answer for S1:

- **A sum of Tensor types** (`Tensor[F32] | Tensor[F16] | ...`). A sum arm
  must be a struct ("a sum variant names a struct"), and a Tensor's rank is
  static (R35), so the sum would need one arm per dtype × rank (5 × 8 =
  40). A file's rank is not known statically either.
- **A rank-erased tensor** `Tensor[F32, *]`, narrowed by a checked
  `t.rank[2]()` (DREAMST G1). This is the right long-term answer: it would
  remove the copy in section 6 together with run-time reshape views
  (#1710). It is a language change (checker, both backends, copy rules),
  and it can arrive without breaking this API. `matrix`/`vector` stay, and
  a variant could later carry such a tensor.
- **One map per dtype** (`f32: Dict[str, FlatF32]`, ...). This loses the
  file's single namespace and turns "names are unique" into an invariant
  across five maps.
- **One generic `Flat[fmt]`.** A storage format cannot be a generic
  parameter (`'T' is not a storage format`, DREAMST G5), so the five
  structs are written out. They are only data; the per-dtype code that
  remains is one `match` arm each.

The sum is closed. A new supported dtype (I32, U8, ...) is a new variant,
so an exhaustive `match` with no `case _` stops compiling until it handles
the new variant. That is deliberate.

## 4. Validation

`load` checks the WHOLE header before it allocates any tensor, so a hostile
header cannot make it allocate more than the file holds. The checks, in
order:

1. The file has at least 8 bytes.
2. 2 <= N <= `max_header_bytes` (100,000,000, the reference reader's
   bound), and 8 + N <= the file size.
3. The header starts with `{` and nests `{`/`[` at most 3 deep (a valid
   header never nests deeper). This is checked on the raw bytes before the
   recursive JSON parser sees them, so a hostile depth cannot exhaust its
   stack. The reference reader (serde_json) stops at depth 128.
4. The header is UTF-8 and well-formed JSON, and its root is an object.
5. No name appears twice. The reference reader keeps the last duplicate;
   velo refuses the file as ambiguous.
6. `__metadata__` is an object of strings with no repeated key.
7. Each entry is an object with `dtype`, `shape` and `data_offsets`, none of
   them repeated (the reference refuses a repeated field too). Any other key
   is ignored, as the reference reader ignores it. While the entry is read,
   `dtype` must be a string, and every extent and offset must be a JSON
   integer: digits only (no sign, fraction or exponent), at most 18 of them,
   so it never wraps.
8. The dtype is one of F32, F16, BF16, F64, I64. Any other dtype is refused,
   including valid ones such as C64 or the F8 family, for which velo has no
   storage format.
9. `data_offsets` has exactly 2 entries, lo <= hi, and hi <= the data length
   (a truncated file fails here).
10. An extent of 0 makes an empty tensor (an empty Array, gitea #1844). The
    element count is bounded by the data length before each multiplication
    by a nonzero extent, so a huge shape cannot overflow.
11. count × dtype size == hi - lo.
12. Sorted by lo, the spans tile the data section exactly: none overlaps
    the one before it, no gap lies between two, and nothing is left at the
    end.

Every check fails with its own message. `pos` is a byte offset in the FILE:
- 0 for the length word;
- the exact offset of a JSON syntax error, a UTF-8 error or a nesting
  violation;
- 8 (the header's start) for other header-level faults, because the JSON
  tree carries no positions;
- `8 + N + lo` for an overlap, gap or tail.

`tests/fixtures/safetensors/bad_*.safetensors` holds one file per refusal
(24 files). The reference reader accepts two of them (C64, the duplicate
name); velo refuses those on purpose. `empty_extent.safetensors` (an extent
of 0) loads as an empty tensor.

## 5. Reading and writing

**Reading:** for each span, one `Array[fmt](count)` and one
`fs.read_into(f, pos, a)` (#1709): the bytes go straight from the file into
the Array, with no `bytes` value in between and no second copy. Peak memory
is the data size plus the header. A read that comes up short (the file
shrank after the size check) is an error, not a partial tensor.

**Writing:** `save` produces exactly the bytes the reference writer
produces, with two qualifications. Velo writes the metadata keys sorted,
whereas the reference's order for two or more keys follows its map. An empty
`__metadata__` is left out, whereas the reference writes `{}` when it is
given `metadata={}`. Tensors are ordered by dtype (I64, F64, F32, BF16, F16, the
reference writer's order, which keeps every tensor aligned to its element
size) and then by name. The header is compact JSON with `__metadata__`
first, padded with spaces. `tools/make_safetensors_fixtures.py --check`
proves the layout against `safetensors.serialize` (0.8.0 at the time of
writing), and the round-trip case proves that velo's `save` of the loaded
`mixed.safetensors` is byte-identical to that file. Each tensor costs one
`to_le_bytes()` copy while it is written. `save` refuses a shape that
disagrees with its data, an extent below 1 and the reserved name
`__metadata__`, before it opens the file. A write that fails (a full disk)
is its IoError: the File is closed with `fs.close_checked` inside the `with`.

## 6. The cost of computing on a loaded tensor

`matrix(name)` COPIES the flat Array into `Tensor[F32](r, c)` one element
at a time: O(n), and twice the memory for that weight while both copies
live. A reshape only takes compile-time extents today. Run-time reshape
views (#1710) turn this into a view with no copy. For S1's few-KB MLP the
copy does not matter. For S3 (GPT-2 small, ~500 MB of F32) it doubles the
peak per weight, so #1710 comes before S3.

## 7. Measured

A 16 MB F32 [2048, 2048] tensor, loaded and summed. The 2026-12-01 lane
box was near idle; each figure is the median of 3-5 runs.

| | native | VM |
|---|---|---|
| DREAMST spike (pure-velo IEEE decoder, 1 MiB `read_at`) | 0.42 s, 25 MB | 53.0 s, 42 MB |
| `safetensors.load` (`fs.read_into`) | 0.006 s, 19 MB | 0.09 s, 40 MB |

The spike's own numbers on a loaded box were 0.46 s native and 59.4 s on the
VM.

## 8. Proof

`tests/lang_cases/codegen/143_safetensors.velo`, pinned ABSOLUTELY by
`tests/unit/test_lang_codegen_safetensors.c` on both backends:

- the MLP (4 -> 8 -> 3, torch.nn.Linear's [out, in] layout) matches the
  fixture script's f64 forward pass within 1e-5;
- every dtype decodes to the script's bytes;
- save -> load is bit-exact, including NaN payloads, -0.0, infinities and
  subnormals, and saving the loaded fixture gives the same bytes;
- every malformed fixture is refused with its own message;
- `save`, `matrix` and `vector` refuse what they cannot represent.

The fixtures are written by `tools/make_safetensors_fixtures.py` with the
Python standard library only (struct + json, no torch), so neither CI nor
the tests need a Python ML stack.

## 9. Workarounds this slice still carries

- `mut spans` in `load` for a too-conservative mutability provenance
  (DREAMST G13).
- A dead `return` after an exhaustive sum `match` (G7).
- Test `main`s that match their errors themselves, because a multi-error
  `main` does not lower natively (G9).
