<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The `image` module: rasters in memory

`image` (gitea #1653, [docs/image-design.md](../image-design.md)) holds a
raster in memory as an ordinary struct over a `Tensor`, so every tensor
kernel reads its pixels with no copy. It is ordinary velo in the stdlib
(`src/velo/lang/stdlib/image.velo`), RUNTIME code an app links; it lowers
natively and answers the same on both backends. This page covers the
types, the tensor conversions (slice IM1), PNG (IM2), the ops (IM3) and
AI bundles (gitea #67, AIC1 and AIC2).

```velo
import image

task main() -> None:
    """A small RGB image, one pixel set."""
    mut im = image.new(4, 3)
    im.pixels[1, 2, 0] = 255
    print(im.width(), im.height(), im.pixels.sum())
```

prints `4 3 255`.

## The types

| Type | `pixels` | Samples |
|---|---|---|
| `Image` | `Tensor[U8, [_, _, _]]` | 0..255 |
| `Image16` | `Tensor[U16, [_, _, _]]` | 0..65535 |
| `ImageF32` | `Tensor[F32, [_, _, _]]` | nominally 0..1, not enforced |

Each has the same four fields and two methods:

- `pixels`: the samples in H x W x C order (numpy's, Pillow's and
  OpenCV's): `pixels[y, x, c]` is channel `c` of the pixel at column `x`
  of row `y`, and `pixels[y, x]` is that pixel's channel vector, even for
  a gray image (C = 1).
- `channels`: a `Channels` (`GRAY`, `GRAY_ALPHA`, `RGB`, `RGBA`), valued
  by its channel count, so `int(im.channels)` is C. Alpha is straight,
  not premultiplied.
- `space`: a `ColorSpace`, what a sample means: `SRGB` (sRGB-encoded,
  the default), `LINEAR` (linear light) or `DATA` (not colour: a mask, a
  depth map, labels). A tag only: nothing converts on its own.
- `meta`: a `Dict[str, str]` of text (a PNG's text chunks, once PNG
  lands).
- `width()` and `height()`: the tensor's extents.

`type AnyImage = Image | Image16 | ImageF32` is what a decoder answers;
`match` it by variant. `Layout` (`HWC`, `CHW`) names a converted tensor's
axis order, and `ImageError` (`msg`, `code`, `offset`, with the `err_*`
codes) is the codec's error, used by the later slices.

## Making one

`new(width, height, *, channels=Channels.RGB, space=ColorSpace.SRGB)`
answers an `Image` of zeros; `new16` and `new_f32` the other two. An
image is at least 1 x 1: a smaller extent FAULTS at the module's check.

`from_pixels(t, *, space=ColorSpace.SRGB)` makes an `Image` over an
H x W x C `Tensor[U8, [_, _, _]]` (`from_pixels16`, `from_pixels_f32` the
other formats): C (1 to 4) picks `channels`. A tensor that is one compact
block is taken as it is, so a write through the image is a write to `t`;
a view (a transpose, a slice) is copied, so an image's pixels are always
one run of bytes. An extent of 0 or a C past 4 FAULTS.

## To and from a model's tensors

```velo
import image

task main() -> None:
    """An image to a normalised CHW tensor, a batch, and back."""
    mut im = image.new(2, 1)
    im.pixels[0, 1, 0] = 255
    t = image.to_tensor(im, mean=[0.5, 0.5, 0.5], std=[0.5, 0.5, 0.5])
    print(len(t), len(t[0]), len(t[0, 0]), t[0, 0, 1], t[1, 0, 1])
    imgs: List[image.AnyImage] = [im, im]
    b = image.stack(imgs)
    print(len(b), len(b[0]))
    back = image.from_tensor(t, mean=[0.5, 0.5, 0.5], std=[0.5, 0.5, 0.5])
    print(back.pixels[0, 1, 0], back.pixels[0, 0, 0])
```

prints `3 1 2 1 -1`, `2 3`, `255 0`.

- `to_tensor(img, *, layout=Layout.CHW, mean=[], std=[])` is
  torchvision's `ToTensor` and `Normalize` in one pass over any
  `AnyImage`: 8-bit samples over 255, 16-bit over 65535, floats as they
  are, then `(x - mean[c]) / std[c]`, rounded once to F32, laid out C x H
  x W (or H x W x C). Each list is empty or has one entry per channel (an
  empty mean is 0s, an empty std 1s); another length, or a standard
  deviation of 0, FAULTS.
- `stack(imgs, ...)` converts each image the same way into one N x C x H
  x W batch (N x H x W x C for `HWC`). Every image has the first one's
  size and channel count, else it FAULTS naming the first that differs;
  the formats may mix.
- `from_tensor(t, *, layout=Layout.CHW, mean=[], std=[],
  space=ColorSpace.SRGB)` undoes it into an 8-bit `Image`: `x * std[c] +
  mean[c]`, times 255, CLAMPED to 0..255 and rounded half to even (a
  model's 1.02 is 255, not the 5 a wrapping store would give; NaN is 0).
  C (1 to 4) picks `channels`. `from_batch(t, i, ...)` reads image `i` of a
  batch.

Each conversion is one native pass on both backends, over the image's
pixels as they are (no copy, any strides), and answers a new tensor.

## Sharing and copying

`im.pixels` IS the image's tensor: a write through it, through a tensor
bound to it (`mut px = im.pixels`), or through a callee's `mut`
parameter is a write to the image. An image follows the rules its fields
follow: a spawn argument, a spawned result and a channel element copy it,
pixels included. A U8 sample stored past 255 wraps (300 reads 44), as
every integer storage format does.

## PNG

```velo
import image

task main() -> int ! image.ImageError:
    """An image to PNG bytes and back, its text kept."""
    mut im = image.new(2, 1, channels=image.Channels.GRAY)
    im.pixels[0, 1, 0] = 200
    im.meta["prompt"] = "a cat"
    data = image.encode_png(im) !
    back = image.decode_png8(data, channels=image.Channels.RGB) !
    print(back.pixels[0, 1, 0], back.pixels[0, 1, 2], back.meta["prompt"])
    return 0
```

prints `200 200 a cat`.

| Task | What it does |
|---|---|
| `decode_png(data: bytes, *, max_pixels=)` -> `AnyImage ! ImageError` | the file as it is stored: a 16-bit file an `Image16`, any other an `Image` (1, 2 and 4-bit gray scaled to 0..255, a palette expanded to RGB, a `tRNS` made alpha) |
| `decode_png8(data, *, channels=None, max_pixels=)` -> `Image ! ImageError` | always 8 bits: 16-bit samples rounded (`(v * 255 + 32767) / 65535`); `channels` converts (gray to RGB replicates, RGB to gray by BT.601 luma `(299 R + 587 G + 114 B) / 1000` rounded, as Pillow, alpha added as 255 or dropped) |
| `load_png(path, *, max_pixels=, max_bytes=)`, `load_png8(path, *, channels=, max_pixels=, max_bytes=)` | the same from a file, read up to `max_bytes`; `! ImageError \| IoError` |
| `encode_png(img: AnyImage, *, level=6)` -> `bytes ! ImageError` | 8 or 16 bits as stored; `level` 0..9 (outside it faults); a float image fails (`err_format`): convert it first |
| `save_png(img, path, *, level=6)` -> `None ! ImageError \| IoError` | `encode_png` written to `path` |
| `png_info(data)` -> `ImageInfo ! ImageError` | `width`, `height`, `depth` (the file's bits per sample), `channels` and `space` (what `decode_png` answers), `interlaced`, `meta`; no pixel decoded |

- **Metadata.** `meta` holds the file's text chunks (`tEXt` and `zTXt`
  are Latin-1, converted to UTF-8; `iTXt` is UTF-8), a later key replacing
  an earlier one: `image.load_png8(p).meta["parameters"]` reads what
  AUTOMATIC1111 writes, `meta["prompt"]` and `meta["workflow"]` what
  ComfyUI writes. `encode_png` writes each entry as an `iTXt` (compressed
  past 1 KiB), keys sorted. A key is a PNG keyword (1 to 79 Latin-1
  characters, no leading, trailing or double space); a value holds no NUL.
- **Colour space.** A file with `gAMA` 1.0 and no `sRGB` decodes as
  `LINEAR`, any other as `SRGB`. `encode_png` writes `sRGB` for SRGB,
  `gAMA` 1.0 for LINEAR and neither for DATA (which decodes as SRGB).
- **Equal images give equal bytes**: one zlib, rows filtered by the least
  sum of absolute differences (libpng's heuristic), keys sorted.
- **Bounds** (an untrusted file cannot take the process down): `max_pixels`
  (`default_max_pixels`, 128 Mpx; 0 for none) is checked from the header
  before anything is inflated (`err_too_large`), and so is the tensor's own
  cap of 2^28 samples whatever `max_pixels` allows (an RGBA image of at
  most 64 Mpx, RGB 89 Mpx); an axis past 2^24 is refused, the decoder's
  memory is held to three times the image's size plus 1 MiB, four times
  for Adam7 (`err_memory`: a stream that inflates past what its header
  implies), text to 256 chunks, 1 MiB of UTF-8 a value and 8 MiB in all
  (`err_metadata`), and `load_png`'s file to `max_bytes`
  (`default_max_bytes`, 256 MiB; `err_input_too_large`). A bad CRC, bad
  compressed data or a bad chunk order is `err_corrupt`, input that ends
  early `err_truncated`, anything else `err_format`; `offset` is the input
  byte where the walker found it (-1 when the decoder did). The budget
  counts the compressed stream too, so a valid file whose stream is far
  larger than its pixels (stored blocks flushed every few bytes) is
  refused with `err_memory`; normal encoders stay well inside it.
  `load_png` holds the file twice while it decodes (the read and its
  bytes), so its peak is about twice the file plus the decode.

Decoding is the vendored stb_image (PNG only, public domain; no stb symbol
leaves the runtime), encoding a writer of velo's over the vendored zlib.

## AI bundles

A bundle ([docs/ai-container-design.md](../ai-container-design.md)) is
ONE PNG: its own image is the main image, so every viewer, browser and
Pillow shows it, and each private `veLY` chunk holds a named layer (a
depth map, a mask, a pose or line map) as a nested PNG, which viewers
skip. A plain PNG is a bundle of no layers.

```velo
import fs
import image

task main() -> int ! image.ImageError | IoError:
    """The layers of a bundle, then its depth map alone."""
    data = fs.read_file("render.png", 0) !.encode()
    for l in image.bundle_info(data) !.layers:
        print(l.name, l.width, l.height, l.depth, int(l.space))
    depth = image.decode_layer(data, "depth") !
    return 0
```

| Name | What it is |
|---|---|
| `Bundle` | `main: AnyImage`, `layers: Dict[str, AnyImage]`, `meta: Dict[str, str]` (the file's text; `main`'s own `meta` is empty), `provenance: bytes` (a C2PA `caBX` manifest store as read, or empty) |
| `decode_bundle(data, *, max_pixels=, max_total_pixels=, max_layers=)` -> `Bundle ! ImageError` | the main image, every layer, the text and the store; a layer of a format this velo does not read is skipped |
| `load_bundle(path, *, max_pixels=, max_total_pixels=, max_layers=, max_bytes=)` | the same from a file; `! ImageError \| IoError` |
| `bundle_info(data, *, max_layers=)` -> `BundleInfo ! ImageError` | `main` (`png_info`'s answer) and `layers`, a `LayerInfo` each (`name`, `width`, `height`, `depth`, `channels`, `space`, `format`; zero sizes for a format this velo does not read), no pixel decoded |
| `decode_layer(data, name, *, max_pixels=, max_layers=)` -> `AnyImage ! ImageError` | one layer, the others skipped; `err_no_layer` (8) when there is none of that name, `err_format` for one of an unknown format |
| `encode_bundle(b: Bundle, *, level=6)` -> `bytes ! ImageError` | the main image as `encode_png` writes it, with `b.meta` and the main image's own `meta` together (a key in both with different values fails `err_metadata`), then one `veLY` chunk per layer in name order, each a nested PNG with the layer's space; equal bundles give equal bytes; a float image, a layer name that is not a PNG keyword or text past the reader's one budget per bundle fails; a bundle past `decode_bundle`'s default `max_layers` or `max_total_pixels` is written and reads back with those raised |
| `save_bundle(b, path, *, level=6)` -> `None ! ImageError \| IoError` | `encode_bundle` written to `path` |

- **A layer's `space`** is its chunk header's, so a depth map or a mask
  keeps `DATA` (a plain PNG cannot say it); its `meta` is its nested
  PNG's text.
- **Bounds.** Each image is held to `max_pixels`, all of them together to
  `max_total_pixels` (`default_max_total_pixels`, 256 Mpx) and the layers
  to `max_layers` (`default_max_layers`, 64), every header read before
  any pixel is inflated (`err_too_large`; 0 for no bound). The text of
  the file and all its layers shares PNG's one budget (256 chunks, 8 MiB;
  `err_metadata`), each nested decode has the decoder's memory budget, and
  a layer may hold no layer or manifest store of its own. A duplicate
  name, a second store or a bad layer header is `err_corrupt`; an error
  inside a layer names it, and its `offset` is a byte of the outer file.
- **The `velo:` keys** (DEC-AIC-3 (b)): `key_prompt`,
  `key_negative_prompt`, `key_model`, `key_model_hash` (the full SHA-256
  hex of the weights), `key_seed`, `key_steps`, `key_cfg_scale`,
  `key_sampler`, `key_scheduler`, `key_denoise`, `key_generator`, each the
  string `velo:<name>`; values are text (integers in decimal). Free keys
  sit beside them. `parse_a1111(text)` reads AUTOMATIC1111's `parameters`
  text (the prompt lines, a `Negative prompt:` line, the `Field: value`
  line, quoted values undone) into them, a field with no key of its own
  as `velo:a1111:<field>`; `a1111_parameters(meta)` writes them back (the
  model hash cut to A1111's 10 digits; `parse_a1111` stores A1111's short
  hash there). `meta["parameters"] = image.a1111_parameters(meta)` makes a
  file A1111's PNG Info reads when it holds at least three fields (A1111
  reads a shorter last line as prompt; its own files always have Steps,
  Sampler, CFG scale and Seed).
- **Provenance is read, never written**: a C2PA store's hash covers the
  file's bytes, which a re-encode changes; sign a saved file with a C2PA
  tool.

## Ops

```velo
import image

task main() -> None:
    """A thumbnail, mirrored, in BGR order for OpenCV."""
    mut im = image.new(640, 480)
    im.pixels[0, 0, 0] = 255
    t = im.resize(64, 48).flip_h().swap_rb()
    print(t.width(), t.height(), t.pixels[0, 63, 2])
    g = im.crop(0, 0, 2, 2).convert(image.Channels.GRAY)
    print(g.width(), int(g.channels), g.pixels[0, 0, 0])
```

prints `64 48 1`, `2 1 76`.

Methods of `Image`, `Image16` and `ImageF32` alike; each answers a NEW
image (pixels, a copy of `meta`, the tags carried) and leaves its own
alone, one native pass on both backends.

| Method | What it answers |
|---|---|
| `crop(x, y, w, h)` | the `w` x `h` pixels whose top left is column `x`, row `y`; a region not inside the image FAULTS |
| `flip_h()`, `flip_v()` | mirrored left to right, top to bottom |
| `rotate90(k=1)` | `k` quarter turns anticlockwise (numpy's `rot90`; any `k`, a negative one clockwise) |
| `swap_rb()` | red and blue swapped, RGB to BGR and back (OpenCV's order); a gray image FAULTS |
| `convert(channels)` | another channel model, by `decode_png8`'s rules (BT.601 luma, gray replicated, alpha added opaque or dropped) |
| `to_u8()`, `to_u16()`, `to_f32()` | another sample format: 8 to 16 bits times 257, 16 to 8 `(v * 255 + 32767) / 65535`, either to floats over its maximum, floats back times it, rounded half to even and clamped (NaN is 0) |
| `to_linear()`, `to_srgb()` | the sRGB curve (IEC 61966-2-1) on colour, alpha untouched, the tag changed: 8-bit samples through an exact table, 16-bit and floats through the formula; an image already in that space is copied, a `DATA` one FAULTS |
| `resize(w, h, *, filter=Filter.BILINEAR, max_pixels=default_max_pixels)` | `w` x `h` through a `Filter` |

`Filter` is `NEAREST` (the source pixel under each new pixel's centre,
`floor((x + 0.5) * in / out)` exactly), `BILINEAR` (Pillow's
`Image.resize(..., BILINEAR)`: a triangle widened by the downscale factor,
so a thumbnail does not alias) or `AREA` (each source pixel weighted by
how much of the new pixel's span it covers: a box average for a whole
factor). With alpha, BILINEAR and AREA filter premultiplied colour and
divide it back out, as Pillow does, so a transparent pixel's colour does
not bleed into its neighbours. An 8-bit BILINEAR resize EQUALS Pillow's
(its fixed-point arithmetic and 8-bit intermediate) whenever the passes
run in Pillow's order, horizontal first; velo takes the vertical pass
first only when the other order's intermediate would be larger than both
images (a wide, short result of a tall, narrow source), and then differs
by at most 1 (3 in premultiplied colour with alpha). A size below 1 x 1,
more pixels than `max_pixels` (0: no bound) or more samples than one
tensor holds FAULTS before anything is allocated; past those, a resize
needs only its two images and one intermediate no larger than the larger
of them.

The BILINEAR resize follows Pillow's own code, so `imageops.c` is under
Pillow's MIT-CMU license as well as velo's runtime license: a program
that imports `image` carries Pillow's notice (LICENSES/MIT-CMU.txt) with
its copies or in its documentation (LICENSE).
