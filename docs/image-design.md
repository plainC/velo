<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# image: an in-memory Image over Tensor, PNG first (gitea #1653)

## Current state (2026-12-11): RULED, IM1 to IM4 built (types, conversions, PNG, ops, fuzz smoke)

Asked by the user 2026-12-01 (#1653: "a typed pixel buffer, essentially a
Tensor of H x W x C, with a pixel format (u8/u16/f32; gray/RGB/RGBA) and a
colour-space tag. GPU-friendly and tensor-compatible") and 2026-12-11
("then png. ... it would be nice if it could be a container format for
ai"); #2089 (vendored stb_image) closed as its duplicate; #67 (the AI
container, 0.1.7) is layered on this type (section 9).
DEC-IMG-1..14 ruled (a) (user, 2026-12-11; section 12); DEC-AIC-* are
#67's (docs/ai-container-design.md). Naming: R246 the module and its
surface (IM1 to IM3), R247 `U16`.

**Built.** IM1a `U16`. IM1: `image.velo`'s types and `new*`; the
conversions `from_pixels*`, `to_tensor`, `stack`, `from_tensor`,
`from_batch`, one native pass each over velo/formats/image.h through the
return kind `VELO_NAT_RET_DECLARED_ARRAY` and the `decl_args` letters `D`,
`B`, `W`, `F`, `G` (section 5). IM2: PNG (`decode_png*`, `load_png*`,
`encode_png`, `save_png`, `png_info`, `ImageInfo`) over vendored
stb_image 2.34 (`src/velo/lib/stb/`, static in `imagepng.c` behind the
section 7 budget, gate stb_symbols; the C core lives there, not in
`imagecore.c`, so stb's TU holds nothing else) and a writer of ours, the
letters `L`, `P`, `R` (written, so `mut`). IM3: section 4's ops as
methods of the three types over `imageops.c` and six rows (`_op8` /
`_op16` / `_op_f32` take every op; three change the format), BILINEAR
equal to Pillow in its pass order (section 4's as built). Pins (all
nightly, `nightly-image`): test_lang_codegen_image (185, 186, 189
`_image_*.velo`), test_imagecore, test_lang_codegen_image_png, test_imagepng,
stb_symbols, image_png_pillow, image_resize_pillow, image_fuzz_smoke.

IM4: image_fuzz_smoke (tools/image_fuzz_smoke.sh over
tests/system/scripts/image_fuzz.velo: seeded hostile PNGs through both
backends, parity-asan and parity-ubsan, with a generator floor) and the
census rows (dos-census F20's probe, F23; hardening.md's resize row).

**Next:** the `--profile` knobs, once profile P2 lands (as zlib's); later
codecs (section 8).

**The design in one paragraph.** A stdlib module `image` whose `Image` is
an ordinary velo struct holding its pixels as a `Tensor[U8, [_, _, _]]`
in H x W x C order (the PIL / numpy / OpenCV order), compact and 64-byte
aligned, plus a `Channels` tag (GRAY, GRAY_ALPHA, RGB, RGBA), a
`ColorSpace` tag (SRGB, LINEAR, DATA) and a text metadata dict.
`Image16` and `ImageF32` are its 16-bit and float twins, `AnyImage` the
sum a decoder answers (DEC-IMG-1). `img.pixels` IS a Tensor: every tensor
kernel reads it with no copy. The AI conversions are fused native
kernels, one pass on both backends. PNG decodes through vendored
stb_image and encodes through a PNG writer of ours over #2091's zlib.

**Measured (sections 4 and 11).** A struct of a rank-3 tensor crosses a
spawn and a channel on both backends. stb's IDAT inflate grows past the
size IHDR implies (up to 4 GiB), so a pixel bound alone does not bound
memory; the allocator budget of section 7 does. Pillow's NEAREST misses
exact ties; 8-bit BILINEAR in the other pass order differs from Pillow by
at most 1 (3 in premultiplied colour with alpha).

**Next slice reads:** section 12's rulings, then the slice's entry in
section 10 and the sections it names.

## 1. Scope and what others offer

**In scope.** One raster in memory: its pixels, its channel model, its
colour-space tag, its text metadata; conversion to and from the tensors
a model eats and emits; PNG in and out with its bounds; a handful of
geometric ops. **Out of scope here.** Drawing, compositing, colour
management (ICC), video, EXIF orientation, animation (APNG), every codec
but PNG, and the multi-image container (#67, section 9).

| Library | In-memory shape | Taken |
|---|---|---|
| Pillow | `Image` with a `mode` ("L", "LA", "RGB", "RGBA", "I;16", "F"), `size=(w, h)`, `info` dict (PNG text), `np.asarray(im)` is HWC | the mode set, `info` as text metadata, the HWC interop |
| torchvision | `read_image` -> `uint8 [C, H, W]`; `ToTensor` = CHW float in [0, 1]; `Normalize(mean, std)`; `v2.functional.resize(antialias=True)` | `to_tensor`'s semantics in one fused pass, the mean/std keywords |
| OpenCV | `Mat` HWC, BGR order, depth U8/U16/F32 | the three depths; NOT BGR (section 2.4) |
| image-rs (Rust) | `ImageBuffer<P, Vec<T>>`: a typed pixel over a flat buffer; `DynamicImage` the enum a decoder returns | the typed twins plus the sum (`AnyImage` = `DynamicImage`) |
| Go `image` | `image.Image` interface, `RGBA`, `Gray16`, `NRGBA` (straight alpha) | straight alpha as the stored form |

## 2. The type (DEC-IMG-1..7)

### 2.1 Representation (DEC-IMG-1, DEC-IMG-2)

```python
enum Channels:                 # DEC-IMG-5: the value IS the channel count
    GRAY = 1
    GRAY_ALPHA = 2
    RGB = 3
    RGBA = 4

enum ColorSpace:               # DEC-IMG-6
    SRGB = 0                   # sRGB transfer, the default
    LINEAR = 1                 # linear light, sRGB primaries
    DATA = 2                   # not colour: a mask, depth, normals, labels

struct Image:                  # 8 bits per channel
    pixels: Tensor[U8, [_, _, _]]   # [H, W, C], compact, C == int(channels)
    channels: Channels
    space: ColorSpace
    meta: Dict[str, str]            # DEC-IMG-10
    def width(self) -> int          # len(self.pixels[0])
    def height(self) -> int         # len(self.pixels)

struct Image16: ...            # pixels: Tensor[U16, [_, _, _]], same fields
struct ImageF32: ...           # pixels: Tensor[F32, [_, _, _]], nominal [0, 1]
type AnyImage = Image | Image16 | ImageF32
```

**DEC-IMG-1, how one type carries three pixel formats.** A velo struct
cannot be generic over a storage format (formats are not types, and a
generic struct's type argument may not be an Array), so:

- (a) **A family plus a sum (RULED)**: `Image` (U8), `Image16`
  (U16), `ImageF32` (F32), each with its own typed `pixels`, and
  `type AnyImage = Image | Image16 | ImageF32` for what a decoder answers
  (the safetensors `FlatTensor` precedent; image-rs's `DynamicImage`).
  A user who wants 8 bits asks for them (`decode_png8`) and never
  matches. Static all the way: `img.pixels[y, x, c]` is an `int` read
  of a U8 with no tag test.
- (b) One `Image` with a `PixelFormat` tag and three tensor fields, two
  of them empty: one name, but every pixel access is a run-time check
  of the tag, the boxing invariant's cousin.
- (c) One `Image` over raw `Array[U8]` bytes plus a format tag (OpenCV's
  `Mat`), typed views through a bit-cast: needs a reinterpreting view
  the Tensor surface does not have, and the same run-time check.
- (d) `Image` (U8) only now, the others when asked: 16-bit PNG and depth
  maps (#67's ControlNet layers) are asked for already.

**DEC-IMG-2, the pixels are a Tensor, shared.** `img.pixels` IS a
`Tensor[U8, [_, _, _]]`: no copy to reach it, every tensor kernel and
view applies, a write through it is a write to the image (the Tensor
aliasing rule, ref-05). Invariants, checked by every native row (a
FAULT naming the row, never undefined behaviour): rank 3; every extent
at least 1; `C == int(channels)`; the tensor is a COMPACT BASE (its own
block, row-major, no view strides), so the bytes are one run a codec, a
`memcpy` to a GPU or an `@extern` can take. `from_pixels` of a view
copies it (`t.copy()`) to restore the invariant. Rank 3 even for gray
(C = 1): one shape rule, and `pixels[y, x]` is always a channel vector.
No row padding: the dense row is what numpy, PIL and torch exchange;
a GPU pitch is the upload's business (GT's `to(g)`).

- (a) **A Tensor, shared (RULED).**
- (b) `pixels: Array[U8]` plus `width`/`height` fields (the safetensors
  shape): no rank-3 indexing, and every kernel re-derives the shape.
- (c) A struct of planes (one rank-2 tensor per channel, CHW storage):
  a model's input order, but every codec and every interop library is
  HWC, and a pixel is no longer one place.

### 2.2 Layout (DEC-IMG-3)

Storage is HWC, always. CHW exists only as the OUTPUT of a conversion
(`to_tensor(layout=Layout.CHW)`, the default, since torch models take
NCHW) and the INPUT of `from_tensor(layout=...)`. `enum Layout: HWC CHW`.

- (a) **HWC storage, CHW by conversion (RULED).** One storage rule;
  the conversion that changes layout also changes dtype and scale, so
  it is one pass either way.
- (b) A layout tag on `Image`, either order stored: every op and codec
  then has two paths.
- (c) CHW storage: the reverse cost for every codec and interop.

### 2.3 Element formats (DEC-IMG-4)

U8 (every 8-bit PNG and nearly every photo), U16 (16-bit PNG, depth maps,
scientific gray), F32 (the model's side, HDR intermediates; the nominal
range [0, 1] is not enforced on store: a model emits what it emits, and
`from_tensor` clamps on the way back). F16 later, with EXR or AVIF.

**The language has no U16.** `velo_dtype_t` reserves id 13 for it
(`dtype.h`) and no slice used it. Options:

- (a) **Add `U16` as a storage format (RULED), slice IM1a**: one
  row in the dtype table (2 bytes, INT class, narrowing wraps like
  `U8`), the bracket's contextual name, both backends' accessors,
  `to_le_bytes`/`from_le_bytes` (safetensors reads F32/F16/BF16/F64/I64
  today; its `U16` is one more variant when asked). A
  tensor-lane slice, small but language-visible (a naming row and a
  ref-05 paragraph). `U32`/`U64` stay reserved.
- (b) Hold 16-bit pixels in `I32`: twice the memory, no language change,
  but the PNG bytes no longer map to the block.
- (c) Hold them in `I16` as bit patterns: a read of 40000 answers
  -25536; wrong at every use.
- (d) No 16-bit in memory: decode 16-bit PNG to F32 [0, 1]. Exact (a
  float holds 16 bits), but twice the memory and no 16-bit encode
  without a round trip.

### 2.4 Channels (DEC-IMG-5)

`Channels` = GRAY, GRAY_ALPHA, RGB, RGBA, valued by channel count. Alpha
is STRAIGHT (not premultiplied), PNG's and Go's `NRGBA` form; a
premultiplied flag joins with compositing, later. A mask is a GRAY
image with `space=DATA`.

- (a) **The four, straight alpha (RULED).** BGR is a channel ORDER,
  not a model: an OpenCV peer gets `img.swap_rb()` (IM3) rather than a
  fifth member every op must handle.
- (b) Add BGR and BGRA members (OpenCV's order as a tag): every op and
  codec checks the order.
- (c) Any channel count 1..N with an optional tag (a feature map as an
  image): an N-channel array is a Tensor, and a codec cannot write it.

### 2.5 Colour space and gamma (DEC-IMG-6)

A TAG, never an automatic conversion. `SRGB` is the default and what an
8-bit PNG without colour chunks is read as. PNG mapping on decode: an
`sRGB` chunk, or none -> `SRGB`; `gAMA` of 1.0 (100000) -> `LINEAR`; any
other `gAMA`, `cHRM` or `iCCP` -> `SRGB` with the chunk's fact recorded
in `meta` (`"png:gamma"`, `"png:icc"` names the profile; its bytes are not
kept in v1). On encode: `SRGB` writes an `sRGB` chunk (rendering intent
perceptual), `LINEAR` writes `gAMA` 100000, `DATA` writes neither.
`to_linear()` / `to_srgb()` (IM3) convert by the sRGB transfer curve
(IEC 61966-2-1, an exact table for U8, the formula for F32) and retag;
they refuse `DATA`.

- (a) **Three tags, explicit conversion (RULED).**
- (b) Real colour management (ICC through lcms2): a dependency and a
  surface for a need nobody has filed.
- (c) No tag: a model's linear output saved as sRGB is the classic
  wrong-gamma bug, and a depth map run through a gamma curve is worse;
  `DATA` exists to say "never convert this".

### 2.6 Copy rules and crossing (DEC-IMG-7)

An `Image` follows the rules its fields already follow; nothing new.
A sync call passes it by reference (the pixels alias); a spawn argument,
a spawned result, a channel element, a `!` ok half deep-copies it,
pixels included (a view is materialised: section 11 measures that a
struct holding a rank-3 run-time tensor crosses a spawn and a `Chan` on
both backends). A data loader that decodes in N tasks pays one copy of
each image back to the consumer; a 1024 x 1024 RGBA is 4 MiB.

- (a) **The Tensor rules unchanged (RULED).**
- (b) Immutable images, shared read-only across tasks with no copy: the
  right answer for big batches, but it needs a shared immutable block
  kind the language does not have (the GT device-region and mm work);
  later, and then for every Tensor, not for images.

## 3. The module surface (working names; DEC-IMG-8, -9, -10)

```python
error struct ImageError:       # zlib's shape (DEC-ZLIB-9)
    msg: str
    code: int                  # one of the err_* constants
    offset: int                # input byte where it was found, or -1

const err_format: int = 1      # not a PNG, or a PNG feature not supported
const err_corrupt: int = 2     # bad CRC, bad zlib data, bad chunk order
const err_truncated: int = 3   # input ended inside the image
const err_too_large: int = 4   # past max_pixels (from IHDR, before decoding)
const err_input_too_large: int = 5  # past max_bytes (load_png's file)
const err_memory: int = 6      # the decode's allocator budget (section 7)
const err_metadata: int = 7    # a text chunk past its bounds, a bad keyword

const default_max_pixels: int = 134217728      # 128 Mpx; section 7
const default_max_bytes: int = 268435456       # 256 MiB of PNG

task new(width: int, height: int, *, channels: Channels = Channels.RGB,
         space: ColorSpace = ColorSpace.SRGB) -> Image          # zeros
task new16(...) -> Image16
task new_f32(...) -> ImageF32
task from_pixels(t: Tensor[U8, [_, _, _]], *,
                 space: ColorSpace = ColorSpace.SRGB) -> Image  # C from t
# from_pixels16, from_pixels_f32 alike

task decode_png(data: bytes, *, max_pixels: int = default_max_pixels)
    -> AnyImage ! ImageError                 # what the file holds
task decode_png8(data: bytes, *, channels: Channels | None = None,
                 max_pixels: int = default_max_pixels) -> Image ! ImageError
task load_png(path: str, ...) -> AnyImage ! ImageError | IoError
task load_png8(path: str, ...) -> Image ! ImageError | IoError
task encode_png(img: AnyImage, *, level: int = 6) -> bytes ! ImageError
task save_png(img: AnyImage, path: str, *, level: int = 6)
    -> None ! ImageError | IoError
task png_info(data: bytes) -> ImageInfo ! ImageError   # IHDR + text, no pixels

task to_tensor(img: AnyImage, *, layout: Layout = Layout.CHW,
               mean: List[float] = [], std: List[float] = [])
    -> Tensor[F32, [_, _, _]]
task stack(imgs: List[AnyImage], *, layout: Layout = Layout.CHW,
           mean: List[float] = [], std: List[float] = [])
    -> Tensor[F32, [_, _, _, _]]              # [N, C, H, W]
task from_tensor(t: Tensor[F32, [_, _, _]], *, layout: Layout = Layout.CHW,
                 mean: List[float] = [], std: List[float] = [],
                 space: ColorSpace = ColorSpace.SRGB) -> Image
task from_batch(t: Tensor[F32, [_, _, _, _]], i: int, ...) -> Image
```

**Decoding (DEC-IMG-8).** `decode_png` answers what the file holds: an
8-bit or lower file is an `Image` (1/2/4-bit gray scaled to 0..255, a
palette expanded to RGB, or RGBA with a `tRNS`), a 16-bit one an
`Image16`; the caller matches. `decode_png8` is the common case with no
match: 16 bits narrowed by `(v * 255 + 32767) / 65535` (rounded), and
`channels=` converts on the way (gray -> RGB replicates, RGB -> gray by
the BT.601 luma Pillow uses, `L = (299 R + 587 G + 114 B) / 1000`
rounded, alpha added as 255 or dropped).

- (a) **Both: the honest sum and the 8-bit shortcut (RULED).**
- (b) Only the sum: every model loader writes the same `match`.
- (c) Only 8-bit: a 16-bit depth map loses 8 bits silently.

**Tensor conversions (DEC-IMG-9).** `to_tensor` is torchvision's
`ToTensor` + `Normalize` in one pass: U8 divided by 255, U16 by 65535,
F32 as is; then `(x - mean[c]) / std[c]` when given (each list empty or
of length C; a wrong length FAULTS); then the layout. `stack` is the
same per image into one `[N, C, H, W]` block (every image the same size
and channel count, else a FAULT naming the first that differs; resizing
is the caller's, IM3). `from_tensor` inverts it: `x * std + mean`, then
times 255, ROUNDED (half to even) and CLAMPED to 0..255, NaN to 0. The
clamp matters: velo's integer narrowing WRAPS (ref-05), so a model's
1.02 stored straight would be 5, not 255. C of 1..4 picks the
`Channels`; any other is a FAULT.

- (a) **Fused native kernels in the image module now (RULED)**:
  one pass, both backends at C speed, pinned by golden values and by
  Pillow + numpy in the interop test. When #1911/#1902/#1905 land, a
  test checks that the velo spelling over them agrees bit for bit.
- (b) Write them in velo over the generic tensor ops: waits for three
  open issues, and costs three passes and two temporaries per image.
- (c) Velo loops over pixels: correct, and 50x slower on the VM.

**Metadata (DEC-IMG-10).** `meta: Dict[str, str]` is UTF-8 text keyed
by a PNG keyword (1-79 bytes of Latin-1 printable, no leading, trailing
or double space). Decode reads `tEXt` (Latin-1, converted to UTF-8),
`zTXt` and `iTXt` (compressed ones inflated through zlib under a cap,
section 7) in file order, a later duplicate key replacing an earlier;
encode writes each entry as `iTXt` (uncompressed below 1 KiB, compressed
above), keys sorted (deterministic bytes). This is what the AI tools
already use: AUTOMATIC1111 writes the prompt, seed, sampler and CFG as a
`tEXt` "parameters"; ComfyUI writes its graph as `tEXt` "prompt" and
"workflow" (JSON). `image.load_png8(p).meta["parameters"]` reads them.

- (a) **`Dict[str, str]`, PNG text chunks (RULED).**
- (b) Structured values (`json.Json`): the module would import json for
  every user; a caller parses the value it knows is JSON.
- (c) No metadata in v1: loses the cheapest AI feature there is.

## 4. Ops (DEC-IMG-11)

Methods on each of the three types, answering the same type, through
one native core per op:

| IM3 (now) | Later |
|---|---|
| `crop(x, y, w, h)` (a COPY: axis-1 slicing is not a Tensor view yet, and the compact invariant wants a base) | bicubic, Lanczos |
| `flip_h()`, `flip_v()`, `rotate90(k)` | arbitrary rotation, affine |
| `resize(w, h, *, filter=Filter.BILINEAR)` with `NEAREST`, `BILINEAR` (antialiased on downscale, Pillow's support-scaled triangle), `AREA` | blur, sharpen, pad/letterbox |
| `convert(channels)` (the decode_png8 rules) | compositing, premultiplied alpha |
| `to_u8()`, `to_u16()`, `to_f32()` (scale by 255/65535, round, clamp) | augmentation over `random.Random` (crop, jitter) |
| `swap_rb()`, `to_linear()`, `to_srgb()` | drawing, text |

Resize is pinned against Pillow's `Image.resize(..., BILINEAR)`: equal
or within 1 LSB per channel, the tolerance recorded per case; the
golden bytes of our own kernel are pinned exactly on both backends.

- (a) **This table (RULED).**
- (b) Only crop and flip now, resize with the augmentation slice.
- (c) Torchvision's `antialias=False` bilinear as the default: matches
  old torch training pipelines, aliases on downscale.

**As built (IM3).** One row per sample format takes every op (`_op8(px,
op, a, b, c, d)`, the op codes in velo/lang/imagelang.h); `to_u16` of an
8-bit or float image and `to_u8` of a 16-bit one are three more rows, and
the other format changes reuse IM1's (`to_f32` is `_to_tensor*` in HWC,
`ImageF32.to_u8` is `_from_tensor`). A crop, flip or rotation is a
strided view of the source (negative strides allowed) copied once
(`velo_image_copy`), so the rows trust no compactness. Decisions taken
inside the ruling:

- **Faults, not errors.** Every op's argument is the program's, not a
  file's, so a bad one FAULTS (a crop outside the image, `swap_rb` of a
  gray image, a resize below 1 x 1, past `max_pixels` (a keyword, default
  `default_max_pixels`, 0 for none) or past one tensor's 2^28 samples),
  checked in velo before any row allocates.
- **Premultiplied alpha.** BILINEAR and AREA filter premultiplied colour
  and divide it back out (Pillow's `RGBa`/`La` round trip), so a
  transparent pixel's colour does not bleed; 8-bit BILINEAR uses Pillow's
  own premultiply (`MULDIV255`) and division.
- **Pass order and the Pillow pin.** 8-bit BILINEAR is Pillow's
  fixed-point arithmetic and 8-bit intermediate, so it EQUALS Pillow when
  the passes run horizontal first. That intermediate is `out_w * in_h`
  samples, unbounded by `max_pixels` (a 1 x 2^24 source resized to
  2^24 x 1); velo runs the vertical pass first when it would be larger
  than both images, which bounds the work buffer by the larger image (in
  samples: 1 byte each on the 8-bit BILINEAR path, a 4-byte float
  otherwise). No weight is held per output coordinate: each pass computes
  an output's taps when it reaches it (up to 256 cached, the rest read on
  the fly), so a resize's memory is its two images, that buffer and a
  fixed few KiB, whatever the extents (measured: 150 MB for a 1 x 1 to
  2^27 x 1 resize, the result's own 128 MB).
  Measured (image_resize_pillow, 84 cases): equal in Pillow's order; in
  the other order within 1 without alpha and within 3 in premultiplied
  colour with alpha (Pillow's 8-bit premultiplied intermediate rounds at
  other places, and a small alpha magnifies it in straight colour).
- **NEAREST** is `floor((x + 0.5) * in / out)` in integers; Pillow's float
  arithmetic lands on the other side of an exact tie (2 to 7 pixels:
  Pillow 0 0 0 0 1 1 1, velo 0 0 0 1 1 1 1), so NEAREST is pinned against
  numpy, not Pillow.
- **AREA** weights each source pixel by its exact overlap with the
  output pixel's span (OpenCV's INTER_AREA on downscale), in double, and
  equals Pillow's BOX at whole factors within 1 (2 with alpha).
- **The curves** refuse DATA and copy an image already in the target
  space (so a second `to_linear()` is not a second curve); 8-bit samples
  go through a table built per call, 16-bit and floats through `pow`.
- **16-bit and float BILINEAR** use Pillow's coefficients in double with
  a float intermediate, rounded once at the end.
- **License (DEC-IMG-15 (a), the user's ruling).** The 8-bit BILINEAR
  path follows Pillow's Resample.c and Convert.c closely enough to equal
  its results, so `imageops.c` is velo's runtime license AND MIT-CMU
  (Pillow's): its notice is LICENSES/MIT-CMU.txt, named in LICENSE's
  third-party list, and a distribution of a program that links the file
  carries it in its documentation (gate spdx_headers, a
  `runtime AND MIT-CMU` row).

## 5. The codec layer (DEC-IMG-12, DEC-IMG-13)

**DEC-IMG-12, the PNG library.** Decoding is the attack surface;
encoding is ours to get right.

| | stb_image decode + our writer (rec.) | stb_image + stb_image_write | libspng over the vendored zlib | lodepng | Wuffs (decode) |
|---|---|---|---|---|---|
| License | public domain / MIT | same | BSD-2-Clause | Zlib | Apache-2.0 / MIT |
| Size | stb_image.h 7.8k lines (25 KB of code with PNG only, measured) + ~500 lines of ours | + stb_image_write.h 1.9k | spng.c 7k lines, one file | ~6.5k + 2k | a very large generated C file |
| 16-bit | decode yes; encode ours | decode only (`stbi_write_png` is 8-bit) | both | both | decode |
| Text chunks | read by our chunk walker; written by our writer | none either way | both | both | read |
| Limits API | none: `STBI_MAX_DIMENSIONS` + our allocator budget | none | `spng_set_image_limits`, `spng_set_chunk_limits` | settings | by construction |
| Hardening | fuzzed upstream, CVE history mostly in JPEG/GIF/PSD/HDR, which `STBI_ONLY_PNG` drops | same | OSS-Fuzz, used by libvips; active (commit 2026-11-16), last release 0.7.4 (2023) | OSS-Fuzz | memory-safe by construction |
| Zlib | its own inflate (unchanged) | own both ways (weaker deflate) | #2091's vendored zlib | own | own |
| Prototyped | yes (section 11) | yes | no: the probe build was refused by this session's permission check | no | no |

- (a) **stb_image for decode (main's #2089 choice) + a PNG writer of ours
  over #2091's zlib (RULED).** The writer is small and fully
  specified (IHDR, `sRGB`/`gAMA`, `iTXt`, IDAT with per-row adaptive
  filtering by the minimum-sum-of-absolute-differences heuristic libpng
  uses, IEND, CRC from zlib's `crc32`), deterministic (one zlib, fixed
  filter choice: golden PNG bytes in tests, as zlib Z1 pins golden
  hex), and writes 16-bit and metadata. A chunk walker of ours (~150
  lines, CRC-checked, bounded) reads IHDR and the ancillary chunks stb
  ignores. Wuffs can replace stb later without an API change.
- (b) stb both ways: no 16-bit encode and no metadata written, so
  DEC-IMG-4 and -10 lose their write half.
- (c) libspng both ways: one hardened library with limits and text
  chunks, over the zlib #2091 vendors anyway. The better library on
  paper; unprototyped here, and a second library to re-vendor on a CVE.
  If the user prefers it, IM2 starts with a prototype of it.
- (d) lodepng: both ways, its own inflate; no advantage over (c).

**The build (DEC-IMG-13).**

- Vendor dir `src/velo/lib/stb/` holding `stb_image.h` unchanged plus
  `VENDOR.txt` (version, upstream commit, SHA-256): stb_image v2.34,
  SHA-256 `dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020`
  (master `6b5799ba`, 2026-12-11). Under (b), also stb_image_write v1.19
  `5d89edc8bffd848f3e138b2a1dbec67aadbed591894bde16ade7c83dc233af9b`.
  stb is dual-licensed (public domain via the Unlicense, or MIT, the
  user's choice); we take the PUBLIC DOMAIN arm, so an app binary that
  decodes PNG owes no notice (MIT would add one, as the Unicode table
  does). `LICENSES/Unlicense.txt`, a `tools/check_spdx.areas` row
  `src/velo/lib/stb/ skip` above the `src/velo/lib/` runtime row, and a
  line in LICENSE's third-party list.
- ONE TU of ours, `src/velo/lib/imagecore.c` (velo_lib), includes the
  header with `STB_IMAGE_STATIC`, `STB_IMAGE_IMPLEMENTATION`,
  `STBI_ONLY_PNG`, `STBI_NO_STDIO` (velo's file layer reads, so
  `--file-root` and `max_bytes` apply), `STBI_MAX_DIMENSIONS (1 << 24)`,
  and `STBI_MALLOC`/`STBI_REALLOC`/`STBI_FREE` routed to the budgeted
  allocator (section 7). **No symbol prefix is needed**, unlike zlib:
  with `STB_IMAGE_STATIC` every stb function is `static`, so the object
  exports only our `velo_image_*` names (measured: gcc and MinGW, `nm`
  shows none of stb's). The unused-static warnings that brings are
  silenced around the include with a `#pragma` (GCC/clang) and
  `#pragma warning` (MSVC), and the TU keeps the target's flags.
- `include/velo/formats/image.h` + `imagecore.c` (velo_lib: stb
  behind the budget, the chunk walker, the PNG writer, the pixel kernels
  of sections 3 and 4) and `include/velo/lang/imagelang.h` +
  `src/velo/lang/imagelang.c` (velo_lang_rt: the row entries emitted C
  calls) + `native_image.c` (the VM's `nat_` wrappers): the regex and
  zlib split. Every row is module-scoped `@native[module="image",
  name=...]`, so both backends run the same C: parity cannot see a wrong
  answer they share, and the unit tests pin pixels and PNG bytes
  absolutely.
- **The row kinds (coordinate with zlib Z1).** A declared `@native` row
  cannot take an Array today (`VELO_NAT_ARG_ARRAY` is typed by a
  checker arm and refused in a declaration; `fs.read_into` has its own
  kind). Z1 adds `bytes` in and out and must pass its `_state:
  Array[U8]`. IM1 needs a declared `Tensor[F, [_, _, _]]` / `[_, _, _,
  _]` parameter (read, and written for the `mut` out forms) and a new
  tensor as a return. Assigned (main, 2026-12-11): Z1 adds ONE general
  argument kind, `VELO_NAT_ARG_DECLARED` (int, float, bool, str, bytes,
  Array or Tensor typed by its declaration, any format and rank, `mut`
  when the row writes) and `VELO_NAT_RET_BYTES`; IM1 adds
  `VELO_NAT_RET_DECLARED_ARRAY` on that seam, a new Array/Tensor of the
  declared return type: the VM mints it in `ctx->arrays`, the C entry
  takes the arena first and returns a `velo_cgarray *` (the native
  return test in `codegen_expr_call.c`, `native_ret_kind` in
  `vm_kinds.c` and the return switch of `typecheck_decl_extern.c`).

## 6. Both backends

Every entry is a row; velo code in `image.velo` does the argument
checks, the `match` over `AnyImage`, the file read (`read(f, n)` under
`max_bytes`) and builds the struct around the tensor a row filled. A
decode is two rows: `_png_info(data)` (IHDR through the chunk walker:
width, height, depth, colour type, interlace; the text chunks) and,
once the velo side has checked `max_pixels` and allocated the
`Tensor[U8, [_, _, _]](h, w, c)`, `_png_decode_into(data, mut px)`,
which decodes with stb into its own buffer and copies into the block
(one `memcpy` of the pixels; stb cannot decode into a caller's buffer).
So the pixel bound is checked in velo, before a byte is inflated, on
both backends identically, and the tensor is velo memory: freed,
rewound and budgeted (`Domain(memory=)`) like any tensor.

## 7. DoS and hardening (DEC-IMG-14)

| Attack | Bound |
|---|---|
| a huge IHDR (65535 x 65535 RGBA16 is 32 GiB) | `max_pixels`, checked from IHDR before decoding (`err_too_large`); `STBI_MAX_DIMENSIONS` 2^24 per axis as a second fence |
| a PNG file of gigabytes | `load_png`'s `max_bytes` on the read (`err_input_too_large`); `decode_png` takes bytes already in memory |
| an IDAT stream inflating past the size IHDR implies (stb grows its buffer by doubling up to 4 GiB before it checks: `stbi__zexpand`) | **the allocator budget**: stb's `STBI_MALLOC`/`REALLOC` go to an allocator that refuses past `3 * raw + 1 MiB` (raw = the larger of the IHDR's filtered size and the decoded pixels; `4 *` for Adam7, whose pass buffer sits beside the image and whose stream outgrows stb's first guess, measured 3.5x by IM2's adversarial review; the budget counts stb's copy of the compressed stream, so a valid file stored far larger than its pixels is refused too: a refusal, never a crash), so the IDAT bomb ends in `err_memory`. A thread-local budget is sound: a decode is one synchronous native call that never parks |
| many or huge text chunks, a `zTXt`/`iTXt` bomb | at most 256 text chunks, 1 MiB per decoded value, 8 MiB in all (`err_metadata`), each inflate through zlib's `Inflater` with `max_output` |
| a chunk length past the input, a bad CRC | the walker checks both (`err_corrupt` / `err_truncated`); stb checks IDAT's own |
| an encode of a huge image | no external input; the output is bounded by `deflateBound` of the pixels |
| a resize to a huge size (IM3) | `max_pixels` (a keyword, default `default_max_pixels`) and a tensor's 2^28 samples, a FAULT before any row runs; the work is the two images, one intermediate no larger than the larger image, and a fixed span cache (no per-output tables) |
| hostile bytes reaching stb | the fuzz smoke (IM4): truncations, bit flips, IHDR extremes, IDAT bombs, chunk floods, through both backends and parity-asan / parity-ubsan; always an `ImageError` or the right pixels, never a crash, a hang or memory past the budget |

**Profiles.** As zlib's (DEC-ZLIB-8): module constants now, read through
`_profile_knob` once profile P2 lands:

| Knob | `hardened` | `default` | `trusted` |
|---|---|---|---|
| `image.*` `max_pixels` | 32 Mpx | 128 Mpx | 0 (only the 2^24 axis fence) |
| `load_png*` `max_bytes` | 64 MiB | 256 MiB | 0 |

128 Mpx covers a 100 Mpx camera frame and every AI output; an RGBA U8
image at the bound is 512 MiB, plus at most the 3x budget during decode.

- (a) **This table and the budget (RULED).**
- (b) main's #2089 sketch, 64 Mpx for every profile: refuses a 100 Mpx
  photo under `default`.
- (c) No allocator budget, the pixel bound only: leaves the IDAT bomb
  measured in section 11 open.

The DoS census gains rows for `decode_png` (pixels, memory, metadata),
`load_png` (bytes) and the fuzz smoke; hardening.md 1.3 gains the knobs.

## 8. Later codecs and sources

- **JPEG decode**: `STBI_ONLY_JPEG` beside PNG is one define and one
  `decode_jpeg`, but stb's JPEG has the longer fuzz history; it lands
  with the fuzz smoke extended to it, or behind Wuffs. JPEG encode
  (stb_image_write has one) on request.
- **Wuffs**: replaces stb's PNG decoder (and gives JPEG, GIF, BMP)
  behind the same rows, memory-safe by construction, when a service
  decodes hostile uploads at scale. Its own DEC.
- **Raster from svg / chart (#1652)**: needs a rasteriser (a separate
  design); its target is an `Image`.
- **AVIF, WebP, EXR**: not in #67's container (PNG, ruled; section 9).

## 9. The AI container (#67)

Its own design: [ai-container-design.md](ai-container-design.md). The
user ruled DEC-AIC-1 (a) (PNG is the container: the main image in IDAT,
each extra layer a nested PNG in a private `veLY` chunk) and DEC-AIC-2
to -6 on 2026-12-11; it builds on this module's types, chunk walker,
stb budget and writer.

## 10. Slices

Each: both backends, codegen-parity cases (`tests/lang_cases/codegen/`,
RELATIVE file paths), `--why-not-native` clean, parity-asan on new
shapes, golden C unit pins where both backends share the core, NEWS,
docs/api by prep, new tests nightly at birth behind a `nightly-image`
row (globs: `image.velo`, `imagecore.c`, `imagelang.c`,
`native_image.c`, `src/velo/lib/stb/`, the tests' own files), Windows
(build-win, the MSVC nightly; fixtures read by relative path).

- **IM0** this document, landed (docs tier) after the rulings.
- **IM1a `U16`** (DEC-IMG-4 (a)): the dtype row, both backends,
  bytes conversions, ref-05 and the census; a tensor-lane slice.
- **IM1 the type, no codec**, in two parts. **IM1-types** (no native
  code): `image.velo`'s three structs, `AnyImage`, the enums,
  `ImageError` and the constants, `new*`, `width`/`height`. **IM1-conv**
  (needs Z1 on master): the return kind `VELO_NAT_RET_DECLARED_ARRAY`
  (section 5), `from_pixels*` (a native compactness check), the native
  `to_tensor`, `stack`, `from_tensor`, `from_batch` with their FAULTS
  (shape, channel count, mean/std length, a non-compact tensor copied).
  Pins: golden values per format and layout (both backends), the clamp
  (1.02 -> 255, -0.1 -> 0, NaN -> 0, ties to even), a round trip
  `from_tensor(to_tensor(x)) == x` for every U8 value and channel
  count, numpy as the oracle where installed (`np.transpose(a / 255,
  (2, 0, 1))`, skip 77 otherwise), a spawn and a `Chan` crossing.
- **IM2 PNG** (needs Z1): vendor stb (section 5), the budgeted
  allocator, the chunk walker, the writer, `decode_png*`, `load_png*`,
  `encode_png`, `save_png`, `png_info`, metadata both ways, `space`
  both ways. Pins: fixtures made by Pillow and checked in (gray 1/2/4/8
  bit, LA, RGB, RGBA, palette with and without `tRNS`, interlaced,
  16-bit gray and RGBA, A1111 and ComfyUI text chunks, `sRGB`, `gAMA`),
  decoded to golden pixel sums and spot pixels; golden PNG bytes of
  `encode_png` per channel model and depth (every OS); `decode(encode
  (x)) == x` for all eight format x channel pairs; Pillow reading our
  files (pixels and `info` text) and our decoder reading Pillow's, both
  ways, skip 77 without Pillow; every `err_*`; the IDAT bomb ending in
  `err_memory` under the budget; a 64 Mpx decode under its rss pin.
- **IM3 ops** (section 4), Pillow as the resize oracle within 1 LSB.
- **IM4** the fuzz smoke (nightly, `tools/fuzz_smoke.sh`'s shape) and
  the DoS census rows; the profile knobs when P2 has landed.
- **Later**: JPEG, Wuffs, rasterising (#1652); #67's container has its
  own slices (docs/ai-container-design.md section 10).

## 11. Measurements (2026-12-11, outside the tree)

- **Struct crossing (velo, `build/src/velo` at 10098abd6).** A struct
  `ImgU8 { px: Tensor[U8, [_, _, _]], layout: Layout }`, a second with
  an F32 tensor, `type Img = ImgU8 | ImgF32` matched by a task, the
  struct as a spawn argument (`im.px.sum()` in the child) and sent
  through a `Chan[ImgU8]`: `tools/parity.sh` PARITY ok, the VM and the
  emitted C agreeing. `len(px[0])` is W, `len(px[y, x])` is C: the
  width/height methods need no shape query (#1899). A U8 store of 300
  reads 44 (wrap), the reason `from_tensor` clamps.
- **stb (PNG only, memory only, static).** stb_image 2.34 and
  stb_image_write 1.19 in one TU, `-std=c11 -O2 -Wall -Wextra
  -Wmissing-prototypes`, gcc and MinGW: no error; warnings only
  `-Wunused-function` from the `static` API; `nm -g` shows only our
  names; 25 KB of text. Fixtures from Pillow 12.1.1 (37 x 23, random
  pixels): gray, LA, RGB, RGBA, palette (decoded to RGB), Adam7
  interlaced and 16-bit gray all decode to Pillow's pixels exactly, and
  the 8-bit ones re-encode to files Pillow reads back equal.
- **The IDAT finding.** stb sizes its inflate buffer from IHDR but
  `stbi__zexpand` doubles it on demand up to `UINT_MAX` before the
  size is checked, so a small IDAT that inflates hugely costs up to
  4 GiB before failing; section 7's budget closes it, and IM4's fuzz
  smoke keeps a case for it.
- **libspng 0.7.4** (tarball SHA-256 `47ec02be...c4234487`, spng.c 6980
  lines): not built; this session's permission check refused the probe
  build, so option (c) of DEC-IMG-12 is unmeasured.

## 12. Decisions (DEC-IMG-*), RULED

The options are in the sections named. Every DEC-IMG below was ruled (a)
by the user on 2026-12-11, as written; the DEC-AIC-* are #67's.

- **DEC-IMG-1** (2.1) `Image` / `Image16` / `ImageF32` + `AnyImage`.
- **DEC-IMG-2** (2.1) pixels a shared, compact, rank-3 `Tensor`.
- **DEC-IMG-3** (2.2) HWC storage, CHW by conversion.
- **DEC-IMG-4** (2.3) add the `U16` storage format (IM1a).
- **DEC-IMG-5** (2.4) GRAY, GRAY_ALPHA, RGB, RGBA; straight alpha; `swap_rb()`.
- **DEC-IMG-6** (2.5) tags SRGB / LINEAR / DATA, explicit conversion.
- **DEC-IMG-7** (2.6) the Tensor crossing rules unchanged.
- **DEC-IMG-8** (3) `decode_png -> AnyImage` plus `decode_png8 -> Image`.
- **DEC-IMG-9** (3) fused native tensor conversions now.
- **DEC-IMG-10** (3) `meta: Dict[str, str]` over PNG text chunks.
- **DEC-IMG-11** (4) the IM3 op set, antialiased bilinear.
- **DEC-IMG-12** (5) stb_image decode + our writer and chunk walker over
  #2091's zlib (libspng the alternative, prototype first).
- **DEC-IMG-13** (5) `src/velo/lib/stb/` unchanged, static linkage, no
  prefix header; one general Array/Tensor row kind shared with zlib Z1.
- **DEC-IMG-14** (7) `max_pixels` 32 / 128 Mpx / none, `max_bytes`
  64 / 256 MiB / none, the 3x allocator budget, text-chunk caps.
- **DEC-AIC-1..6** are #67's: docs/ai-container-design.md section 9.
