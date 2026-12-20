<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The `safetensors` module: model weights from PyTorch and Hugging Face

`safetensors` (gitea #1707) loads and saves the safetensors format: an
8-byte header length, a JSON header naming each tensor's dtype, shape and
byte span, then the raw little-endian data. It is ordinary velo in the
stdlib (`src/velo/lang/stdlib/safetensors.velo`). It lowers natively, boxes
nothing, and both backends read the same values. The design note is
[`../safetensors-design.md`](../safetensors-design.md).

```velo
import safetensors

task run(path: str) -> int ! safetensors.SafetensorsError | IoError:
    """Load a layer's weights and run it on one input row."""
    st = safetensors.load(path) !
    w1 = st.matrix("fc1.weight") !      # Tensor[F32], [out, in]
    b1 = st.vector("fc1.bias") !        # Array[F32]
    mut x = Tensor[F32](1, len(w1[0]))
    x[0, 0] = 1.0
    h = x.matmul(w1.transpose())
    for j in range(len(b1)):
        print(max(0.0, h[0, j] + b1[j]))
    return 0
```

## Surface

- `load(path) -> Safetensors ! SafetensorsError | IoError`: reads and
  validates the whole file. The header is checked completely before any
  tensor is allocated. Each tensor is then read straight into its Array
  (`fs.read_into`, no intermediate copy).
- `save(path, st) -> None ! SafetensorsError | IoError` writes the bytes
  the Python `safetensors` library writes for the same tensors and metadata
  (with the metadata keys sorted, and an empty `__metadata__` left out). A
  failed write is its IoError. It refuses a shape that disagrees with its data, an extent below
  1, and a tensor named `__metadata__`.
- `Safetensors`: `tensors: Dict[str, FlatTensor]` and
  `metadata: Dict[str, str]` (the file's `__metadata__`). `st.matrix(name)`
  is a rank-2 F32 tensor as a `Tensor[F32]` (a copy; see the design note,
  section 6). `st.vector(name)` is a rank-1 F32 tensor's `Array[F32]`: the
  stored Array itself, shared, not a copy. Both fail on a missing name, a
  wrong rank, a wrong dtype or a shape that does not hold the data.
- `FlatTensor = FlatF32 | FlatF16 | FlatBF16 | FlatF64 | FlatI64`: each
  variant holds `data: Array[fmt]` (row-major) and `shape: List[int]`.
  Narrow one with `match`:

  ```velo
  match st.tensors["emb"]:
      case safetensors.FlatF16(data, shape):
          print(shape, data[0])
      case _:
          pass
  ```

- `SafetensorsError(msg, pos)`: `pos` is the byte offset in the file where
  the fault was found: exact for a length, JSON-syntax, UTF-8, nesting or
  data-coverage fault; 8 (the header's start) for any other fault in a
  header entry; -1 when no file position applies.
- `max_header_bytes`: the largest header `load` accepts (100,000,000).

## What is refused

Any dtype other than F32, F16, BF16, F64 and I64; duplicate names or keys; a
header nesting
deeper than 3; and every structural fault
the format defines (a bad length, bad JSON, offsets out of range or
reversed, overlapping spans, gaps, uncovered trailing bytes, and a shape
whose size disagrees with its span). Keys the format does not define are
ignored, as the reference reader ignores them. The full list, in order, is
section 4 of the design note.
