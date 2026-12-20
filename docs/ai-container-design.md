<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The AI image container: a PNG bundle (gitea #67)

## Current state (2026-12-11): RULED, AIC1 to AIC4 built (complete)

Asked in #67 (an image container for AI work: rich metadata, several
images in one file, lossless, a preview any viewer opens, provenance).
The user ruled DEC-AIC-1 (a) (**PNG is the container**) and DEC-AIC-2
(d), -3 (b), -4 (a), -5 (a), -6 (a) on 2026-12-11 (section 9).
Built on the image module (#1653, docs/image-design.md, complete):
`Image` / `Image16` / `ImageF32`, `AnyImage`, `ColorSpace`, `meta:
Dict[str, str]`, the chunk walker, stb behind its budget, our writer.
Naming: R253 the bundle surface (section 4, the `velo:` key constants
and the A1111 helpers). **Built: AIC1**, the read side: `Bundle`,
`LayerInfo`, `BundleInfo`, `bundle_info`, `decode_bundle`,
`decode_layer`, `load_bundle`, `err_no_layer` and section 5's bounds,
over `velo_png_layers`, the walker's `veLY`/`caBX` counts and
`_png_meta`'s cap (pins: test_imagepng, test_lang_codegen_image_png's
`bundle_*`, fixtures by tools/make_bundle_fixtures.py; nightly,
`nightly-image`). **AIC2**, the write side: `encode_bundle`,
`save_bundle` over `velo_png_layer_chunk` (pins: `bundle_write`,
`test_png_layer_chunk`, Pillow reading a velo bundle in
`image_png_pillow`). **AIC3**: the `key_*` constants, `parse_a1111`,
`a1111_parameters` (pin `bundle_a1111`). **AIC4**: bundle cases in
`image_fuzz_smoke`, census F24, hardening.md's row. **Next**: none.

**The design in one paragraph.** A `Bundle` is a main image, named
layers and the file's text: `Bundle(main: AnyImage, layers: Dict[str,
AnyImage], meta: Dict[str, str])`. On disk it is ONE ordinary PNG: the
main image is the PNG's own IHDR/IDAT (every viewer shows it), `meta`
is its `iTXt` chunks (as `encode_png` writes them today), and each
layer is one private, ancillary, unsafe-to-copy chunk `veLY` after the
IDAT, holding a small header (version, payload format, colour space,
name) and then a complete nested PNG of the layer as `encode_png`
writes it. A plain PNG is a bundle with no layers; a bundle is a plain
PNG to everything else. Decoding reuses the walker and the stb budget
per nested PNG, with three new bounds: the layer count, a total pixel
budget across the main image and all layers, and one text budget for
the whole file; a layer may not nest layers.

**Measured (section 8).** Pillow 12.1.1 opens a PNG holding a `veLY`
chunk before or after IDAT with no warning and the right pixels, and
`save` drops the chunk. velo's `decode_png` (VM; the walker plus stb)
decodes both placements unchanged: the walker already accepts any
ancillary chunk. The libcrypto velo links for TLS (3.5.5) signs and
verifies ES256 and Ed25519, hashes SHA-256 and has X.509 chain, OCSP
and RFC 3161 APIs: C2PA needs no new dependency, but about 3k lines of
new code (CBOR, COSE, JUMBF, claim, verification), its own epic.

**Rulings (section 9).** DEC-AIC-2 (d): read the `caBX` store as
`Bundle.provenance`, never write it, sign with an external tool after
saving. DEC-AIC-3 (b): a documented `velo:` key set beside free keys,
plus `a1111_parameters` / `parse_a1111`. DEC-AIC-4 (a): `veLY`, nested
PNG, F32 layers refused, format byte 2 reserved. DEC-AIC-5 (a):
`Bundle.meta` holds the file's text. DEC-AIC-6 (a): in module `image`.

**Slices (section 10).** AIC0 to AIC4, all built. Later, on request:
C2PA signing (DEC-AIC-2's option (a)), F32 layers (DEC-AIC-4 (b)).

## 1. What #67 asks, and what PNG gives

| #67 asks | The bundle |
|---|---|
| a preview any viewer opens | the main image IS the PNG's image; no separate preview |
| rich metadata (prompt, model, seed, CFG) | `iTXt` chunks, `Dict[str, str]`; A1111 and ComfyUI's `tEXt` read as today; DEC-AIC-3 |
| several images (ControlNet depth, pose, line maps, masks) | `veLY` layers, each its own size, depth, channels and colour space |
| lossless or tunable compression | lossless only (PNG); `level` 0..9 tunes size against time |
| provenance (C2PA) | `caBX`, C2PA's defined PNG embedding; DEC-AIC-2 |
| GPU-aligned data, a separate metadata page | NOT this container: a compressed PNG cannot be mapped. The pixels are 64-byte aligned once decoded (#1653); a training cache that wants mmap-ready tensors writes `safetensors` (stdlib) |

The last row is what DEC-AIC-1 (a) gave up against its options (c) and
(d) (section 9); it is said here so nobody expects it of the bundle.

## 2. The type

```python
struct Bundle:
    """A main image, named layers and the file's text, as one PNG."""
    main: AnyImage
    layers: Dict[str, AnyImage]    # "depth", "mask", "pose", "canny", ...
    meta: Dict[str, str]           # the file's text chunks (DEC-AIC-5)
    provenance: bytes              # the caBX store as read; never written (DEC-AIC-2)
```

- A layer is any `AnyImage` a PNG can hold: an `Image` or `Image16` of
  1 to 4 channels, in any `ColorSpace`. A depth map is an `Image16`
  GRAY with `DATA`, a mask an `Image` GRAY with `DATA`, a pose or line
  map an `Image` RGB with `SRGB`. An `ImageF32` layer fails with
  `err_format` (DEC-AIC-4 (a)), as `encode_png` fails it today.
- A layer's size is its own: the module does not require it to equal
  the main image's (a pose map at the model's resolution is common).
  A caller that needs it checks it.
- Layer names follow the PNG keyword rule the text keys follow (1 to 79
  Latin-1 printable characters, no leading, trailing or double space;
  `keyword_ok` in imagepng.c), so one rule serves both. The writer puts
  layers in sorted name order: equal bundles give equal bytes.
- A layer's own `meta` rides in its nested PNG's `iTXt`, so a layer can
  carry what made it (a free key, `"preprocessor": "depth_anything_v2"`).
- `provenance` is the raw C2PA manifest store of a `caBX` chunk as
  decoded (empty when none). `encode_bundle` never writes it: the
  store's hard binding hashes the file bytes, which a re-encode changes,
  so it would be a broken claim. A caller builds a `Bundle` with `b""`
  there; signing is a C2PA tool's job after `save_bundle`.

## 3. The chunk (DEC-AIC-4)

**The name `veLY`.** The PNG spec reads a property from bit 5 (the
case) of each of the four letters:

| Letter | Case | Means |
|---|---|---|
| `v` | lower | ancillary: a decoder that does not know it skips it and still shows the image |
| `e` | lower | private: not a registered public chunk (no PNG registry entry needed) |
| `L` | upper | reserved bit, must be upper case in PNG 1.2 and 3 |
| `Y` | upper | NOT safe to copy |

"ve" is velo's prefix, "LY" layer. **Unsafe to copy is deliberate**:
the spec tells an editor that changes the critical chunks (the image
itself: a crop, a resize, a re-paint) to DROP an unknown unsafe chunk.
A depth map or a mask is only meaningful for the pixels it was made
from, so an edited image losing its layers is right, and keeping a mask
that no longer lines up would be wrong. C2PA chose the same bits for
`caBX`. A tool that only edits text chunks keeps the layers.

**The payload**, one chunk per layer:

| Bytes | Field |
|---|---|
| 1 | version, 1 |
| 1 | format: 1 a nested PNG (DEC-AIC-4 (a)); 0 refused; 2 reserved for a deflated raw F32 tensor (option (b)) |
| 1 | `ColorSpace` of the layer (0 SRGB, 1 LINEAR, 2 DATA): authoritative, because a PNG cannot say DATA (decode reads "no colour chunk" as SRGB, docs/image-design.md 2.5) |
| 1 | flags, 0 (a reader refuses a non-zero one: room for later) |
| 1..79 | the layer name, Latin-1 |
| 1 | NUL |
| rest | a complete PNG of the layer (signature, IHDR, ..., IEND) as `encode_png` writes it |

The width, height, depth and channels are NOT repeated in the header:
the nested IHDR holds them and `bundle_info` reads them from there, so
the two can never disagree. The nested PNG is a real PNG: a tool that
extracts the chunk data past the NUL gets a file any viewer opens.

**CRC.** The outer chunk carries the ordinary PNG CRC over type and
data, checked by the walker (`chunk_at`) like every chunk; the nested
PNG's chunks carry their own, checked when the layer is walked. No
second checksum is invented.

**Formats a reader does not know.** A later velo may write format 2 (or
another) under the same version byte, so an older reader must not fail
the whole file on it: `decode_bundle` SKIPS a layer of an unknown format
(the bundle it answers lacks that name), `bundle_info` lists it with its
`format`, `space` and name and zero `width`, `height` and `depth`
(`channels` GRAY: the field has no "none"), and `decode_layer` of it
fails `err_format`. A version byte other than 1 is a different header
and fails `err_corrupt`: the version is bumped only for a change an
older reader cannot skip.

**Order.** The writer puts `veLY` chunks after the last IDAT and before
IEND, so a streaming or progressive reader has the whole preview before
the first layer byte (a 16-bit depth layer can be as large as the main
image). The PNG spec allows ancillary chunks there (tEXt and tIME often
sit there). The reader accepts `veLY` anywhere between IHDR and IEND
(measured, section 8). C2PA (2.2, A.3.2) RECOMMENDS `caBX` before IDAT
and calls data after IDAT "bad form"; that wording is C2PA's, not the
PNG spec's, and the C2PA hard binding hashes every byte outside `caBX`
wherever the layers sit, so a signed bundle signs its layers.

## 4. The surface (R253; DEC-AIC-6 (a) places it in `image`)

```python
struct LayerInfo:
    """A layer as `bundle_info` reads it: its nested IHDR, no pixel."""
    name: str
    width: int
    height: int
    depth: int                 # bits per sample in the file
    channels: Channels
    space: ColorSpace
    format: int                # the payload format byte (1: PNG)

struct BundleInfo:
    main: ImageInfo            # the existing png_info answer
    layers: List[LayerInfo]    # in file order

task bundle_info(data: bytes, *, max_layers: int = default_max_layers)
    -> BundleInfo ! ImageError
task decode_bundle(data: bytes, *, max_pixels: int = default_max_pixels,
                   max_total_pixels: int = default_max_total_pixels,
                   max_layers: int = default_max_layers)
    -> Bundle ! ImageError
task decode_layer(data: bytes, name: str, *,
                  max_pixels: int = default_max_pixels,
                  max_layers: int = default_max_layers)
    -> AnyImage ! ImageError                 # one layer, the rest skipped
task load_bundle(path: str, *, max_pixels: int = default_max_pixels,
                 max_total_pixels: int = default_max_total_pixels,
                 max_layers: int = default_max_layers,
                 max_bytes: int = default_max_bytes)
    -> Bundle ! ImageError | IoError
task encode_bundle(b: Bundle, *, level: int = 6) -> bytes ! ImageError
task save_bundle(b: Bundle, path: str, *, level: int = 6)
    -> None ! ImageError | IoError
```

- The verbs are the ones R246 already gave `image` (`decode_png`,
  `encode_png`, `load_png`, `save_png`, `png_info`) with the noun
  `bundle`: `image.decode_bundle(data)`, `image.bundle_info(data)`. No
  new verb. `decode_layer` exists because the common consumer wants one
  map ("give me the depth") from a big file, and it then pays for one
  nested decode only.
- `decode_png` of a bundle keeps working and answers the main image
  (layers skipped, as any viewer does). `decode_bundle` of a plain PNG
  answers a bundle with no layers.
- A `decode_layer` name the file does not hold fails with a new
  `err_no_layer` (8) naming it, so a caller can tell "not there" from
  "broken".
- `Bundle.meta` and the main image's `meta`: DEC-AIC-5 (a). One
  asymmetry follows: `bundle_info(d).main.meta` is the file's text (it is
  `png_info`'s answer) while `decode_bundle(d).main`'s `meta` is empty
  and the text is in `Bundle.meta`.

**The rows.** The walker (`velo_png_info`) counts `veLY` and `caBX`
chunks and records the first `caBX`'s span; `_png_info`'s vector gains
those four slots. One new walker entry in imagepng.c, `velo_png_layers`
(a second pass of the walk the header already made), reads each `veLY`
header: the payload's offset and length, the format and space, the name,
checked (version, flags, space, keyword). `image.velo` reads them
through one `_png_layers(data, mut v: Array[I64]) -> str` row (offsets
in `v`, names as the NUL blob `_png_meta` answers) and does the rest:
the duplicate check (a `Dict` of the names, linear), then per layer the
EXISTING `_png_info` row over `data[off:off + n]` (one copy of the
compressed bytes per layer; a `(data, off, n)` row variant is the
optimisation if a profile shows it), whose `veLY` and `caBX` counts
must be 0 (depth 1), then the existing decode rows. `_png_meta` gains a
`cap` argument (the decoded bytes the call may still answer), so one
text budget spans the bundle: velo passes what the earlier images left.
The writer is velo: `encode_png` per layer and one row
`_png_layer_chunk(name, space, payload, mut st)` that frames a finished
`veLY` chunk (the name as Latin-1, the CRC); the chunks go before the
main PNG's IEND, the last 12 bytes `encode_png` writes (checked before
the splice). `encode_bundle` holds the text to the same one budget per
bundle the reader does, so velo never writes a bundle it refuses; a
bundle past the default `max_layers` or `max_total_pixels` is written and
reads back with those bounds raised.

## 5. DoS bounds

The image module's bounds stay as they are for every nested PNG; the
bundle adds the bounds a file of many images needs.

| Attack | Bound |
|---|---|
| thousands of `veLY` chunks | `max_layers`, default 64 (a ControlNet stack is under 16), counted by the walker before any layer is read: `err_too_large` |
| one huge layer | `max_pixels` per layer, from the nested IHDR before decoding, as `decode_png` |
| many layers each just under `max_pixels` | `max_total_pixels` across the main image and every layer, default 256 Mpx (twice `max_pixels`; 0 for no bound, checked on its own whatever `max_pixels` is); summed from the IHDRs before any pixel is inflated. At the default, 256 Mpx of RGBA16 is 2 GiB of kept tensors, twice what one `decode_png` may keep; `hardened` keeps 64 Mpx |
| a nested IDAT bomb | the stb allocator budget of image-design section 7, unchanged: each nested decode is one synchronous call with its own `3 * raw + 1 MiB` (4x Adam7) budget |
| text floods spread over many nested PNGs | ONE text budget for the whole bundle: 256 chunks (summed by velo from each header's count before any text is read) and 8 MiB of decoded text in all (the remaining budget passed to each `_png_meta` call, charged with every value decoded, one a repeated key replaces included), so 64 layers do not multiply it |
| a layer holding layers (recursion), or a `caBX` inside a layer | depth 1: a nested PNG whose header walk counts a `veLY` or `caBX` chunk is `err_corrupt` (image.velo reads the counts off the nested `_png_info`) |
| a layer name colliding, a bad header | a duplicate name (found through a `Dict`, linear in the layer count even under `trusted`), a version other than 1, a format byte 0, a non-zero flags byte, a space byte past 2 or a bad keyword is `err_corrupt`; an unknown format is skipped (section 3) |
| a payload that is not a PNG, a truncated nested PNG | the nested walk's own `err_format` / `err_truncated`; an offset the nested error carries (>= 0) is translated into the OUTER file (the payload's offset plus it), an error with none (-1: the pixel checks, stb's decode) stays -1 |
| a huge or second `caBX` | its bytes are copied once into `provenance`, bounded only by `max_bytes`; a second store is `err_corrupt` (C2PA makes several invalid) |
| the copies | each nested slice is one copy of its payload (all of them together at most the file); `decode_bundle` holds them until it returns, so its peak is about twice the file plus the pixels kept (`bundle_info` and `decode_layer` hold one at a time). A `(data, off, n)` row variant would drop them if a profile asks |
| a huge file | `load_bundle`'s `max_bytes`, as `load_png` |
| hostile bytes in general | `image_fuzz_smoke`'s bundle cases (truncations, flips with and without the CRC fixed, layer floods, nested bombs, duplicate names, nested layers, trailing bytes) through both backends and parity-asan / parity-ubsan; a bundle that decodes is encoded and decoded again equal |

**Profiles.** `max_layers` and `max_total_pixels` are module constants
now and `_profile_knob` rows once profile P2 lands:

| Knob | `hardened` | `default` | `trusted` |
|---|---|---|---|
| `max_layers` | 16 | 64 | 0 (no bound) |
| `max_total_pixels` | 64 Mpx | 256 Mpx | 0 |

## 6. What other tools do with the file

- **Viewers and decoders** (libpng, browsers, OS viewers, stb, velo's
  own `decode_png`): an unknown ancillary chunk is skipped by the PNG
  spec's rule, so they show the main image. Measured: Pillow and velo
  (section 8). Not measured here: the browsers and OS viewers; AIC2's
  interop pin is Pillow, the one oracle the suite already uses.
- **Re-encoders** (Pillow `save`, GIMP export, image hosts and chat
  apps that recompress): they write a new PNG and drop the layers, as
  they drop A1111's parameters today. Measured: Pillow `save` drops
  `veLY`. That is the format's honest limit: the layers survive a copy
  of the FILE, not a re-encode by a tool that does not know them.
- **Editors that change the image**: must drop unsafe-to-copy chunks
  (the spec); by design (section 3).
- **Text editors of metadata** (exiftool and the like): copy unknown
  chunks they do not change; not measured here.
- **Reading the layers from Python** without velo: Pillow exposes
  unknown chunks only through `PngImagePlugin.ChunkStream`; a 20-line
  reader (walk the chunks, take `veLY`, split at the NUL, open the rest
  with Pillow) is the recipe the reference page gives, and AIC2's
  interop test IS that reader.

## 7. Interop with A1111 and ComfyUI

Already readable (IM2): `image.load_png8(p).meta["parameters"]` is
A1111's one-line parameters text; ComfyUI's `prompt` and `workflow`
are JSON strings. A bundle decoded from such a file has those keys in
`Bundle.meta` and no layers. Writing: free keys are written as given,
so a caller that sets `meta["parameters"]` makes a file A1111's "PNG
Info" tab reads. AIC3 (DEC-AIC-3 (b)) adds `a1111_parameters(meta)
-> str` (the `velo:` keys as A1111's line) and `parse_a1111(text) ->
Dict[str, str]` (the reverse, best effort, unknown fields kept as
`velo:a1111:<field>`), so the two directions are one call each.

## 8. Measurements (2026-12-11, outside the tree)

The probe scripts are kept beside the lane notes
(`$VELO_SCRATCH/notes/aic1-probe/`); AIC1's checked-in fixtures
(`tools/make_png_fixtures.py`, Pillow's bundles) re-pin the Pillow and
velo claims in the tree.

- **Pillow 12.1.1.** An 8 x 6 RGB PNG with a `veLY` chunk (an earlier
  3-byte header without the flags byte, then a
  nested 16-bit gray PNG made by Pillow) placed after IDAT, and a second
  file with it before IDAT: `Image.open` + `load` give the right size,
  mode and pixels, with no warning, for both. `save` of either writes a
  file with no `veLY`.
- **velo** (`build/src/velo` at 20db2884a, VM, caged): `image.decode_png`
  decodes both files to the right pixels; `png_info`'s walker accepts
  the chunk in both places (an unknown ancillary chunk only marks IDAT
  as over when it follows it). No walker change is needed for a plain
  read.
- **libcrypto 3.5.5** (the one `velo_lib` links for TLS when found): a
  probe signs and verifies ES256 (P-256) and Ed25519 through
  `EVP_DigestSign`/`Verify`, hashes SHA-256, builds an `X509_STORE`
  chain context and parses the C2PA claim-signing EKU OID
  1.3.6.1.4.1.62558.2.1; `cms.h`, `ocsp.h` and `ts.h` (RFC 3161) are
  installed. COSE wants ES256 as raw r||s, so the DER signature is
  converted (`ECDSA_SIG_get0`): a few lines.
- **C2PA 2.2, read for DEC-AIC-2.** `caBX` is "ancillary, private, not
  safe to copy", recommended before IDAT; one manifest store per asset
  (several make them all invalid). Signatures are `COSE_Sign1_Tagged`
  (ES256/384/512, PS256/384/512, Ed25519), the chain in header 33
  (`x5chain`). A time-stamp is optional, but without one the manifest
  stops validating when the certificate expires. The signer certificate
  needs the claim-signing EKU, and a validator calls a manifest
  "trusted" only when the chain reaches an anchor of the C2PA Trust List
  (a commercial CA). OCSP stapling is checked, online OCSP optional. The
  store is JUMBF (ISO 19566-5) superboxes with CBOR content: claim,
  assertions (a hard binding over the file bytes with `caBX` excluded,
  `c2pa.actions` with `c2pa.created`), signature. velo has no CBOR,
  COSE or JUMBF code today, and no SHA-256 in velo (`hashlib` is SHA-1;
  libcrypto has it). The reference SDK, c2pa-rs, is a multi-crate Rust
  workspace.

## 9. Decisions (DEC-AIC-*), RULED

Every DEC below was ruled by the user on 2026-12-11, as marked; the
options stay for the record.

**DEC-AIC-1 the file format: RULED (a)** (user, 2026-12-11).

- (a) **(RULED)** PNG as the container: the main image in IDAT (the
  preview is the image itself, every viewer opens it), metadata in
  `iTXt`, each extra layer a PNG in a private ancillary chunk, C2PA's
  defined PNG embedding (`caBX`); lossless only.
- (b) AVIF via libavif: HEIF items carry auxiliary images (alpha, depth)
  natively, 10/12-bit, lossy or lossless, C2PA and XMP standardised;
  libavif plus an AV1 codec (dav1d to decode, libaom or SVT-AV1 to
  encode) is a large dependency, and older viewers do not open it.
- (c) A velo format in safetensors' shape: an aligned header page (JSON
  metadata), raw tensors at 64-byte (or 4 KiB) offsets ready to `mmap`
  and upload, an embedded PNG preview; GPU-friendly, readable by no
  viewer except through the preview.
- (d) Both (a) for exchange and (c) for the training cache.

**DEC-AIC-2 provenance: RULED (d).**

- (a) Write and verify C2PA in velo. Cost: no new dependency (libcrypto
  has every primitive, section 8), but new code of about 3k lines: a
  CBOR encoder and a bounded decoder (~700 C lines; the decoder is new
  attack surface and joins the fuzz smoke), COSE_Sign1 (~250), JUMBF
  boxes (~300), the claim and assertions (~500 velo), verification
  (hard-binding hash with exclusions, signature, chain to caller-given
  anchors, EKU, validity, stapled OCSP: ~600), an optional RFC 3161
  time-stamp over `httpclient` (~300). It exists only where OpenSSL is
  found (as `tls`), so a build without it lacks it. An interop oracle
  (c2patool) is not installed here. And a velo-signed manifest is
  "valid" but "untrusted" in the Content Credentials viewers unless the
  user holds a certificate from a CA on the C2PA Trust List: the code
  alone does not make it trusted. Its own epic, sized like zlib.
- (b) Carry an existing manifest through untouched. Not achievable as
  stated: the hard binding hashes the file bytes, and `encode_bundle`
  writes new IDAT bytes, so a carried store is INVALID in the output
  the moment velo re-encodes. Writing it would put a broken claim of
  provenance into a file.
- (c) Later: the bundle neither reads nor writes `caBX`.
- (d) **(RULED)** Read, never forge: `decode_bundle` exposes the
  raw store as `Bundle.provenance: bytes` (empty when none; one store at
  most, a second is `err_corrupt` as C2PA makes it invalid), so a caller
  can hand it to a verifier; `encode_bundle` never writes it (the bytes
  would no longer match), and the docs say so. Signing is done AFTER
  saving by a C2PA tool (c2patool signs a PNG in place, inserting
  `caBX` before IDAT; our walker reads such files). (a) stays the
  later epic if the user wants velo to sign itself.

**DEC-AIC-3 the metadata schema: RULED (b).**

- (a) Free keys only, A1111/ComfyUI read for interop.
- (b) **(RULED)** A documented `velo:` key set beside free keys:
  `velo:prompt`, `velo:negative_prompt`, `velo:model` (name),
  `velo:model_hash` (the full 64-hex SHA-256 of the weights, supplied by
  the caller: velo has no SHA-256; `a1111_parameters` writes its first 10
  digits, A1111's short "Model hash"), `velo:seed`,
  `velo:steps`, `velo:cfg_scale`, `velo:sampler`, `velo:scheduler`,
  `velo:denoise`, `velo:generator` (the program); integers in decimal,
  floats in velo's shortest round-trip form; module constants name the
  keys (`image.key_prompt`, ...) so a typo is a compile error. Values
  stay strings (DEC-IMG-10 (a)); no struct, nothing parsed on decode.
  The `:` is legal in a PNG keyword. Plus AIC3's two A1111 helpers
  (section 7).
- (c) (b) and also write A1111's `parameters` line automatically on
  every encode: duplicates the data in every file; (b)'s helper does it
  on request.

**DEC-AIC-4 the layer chunk and its payload: RULED (a)** (the on-disk
format is forever; section 3 gives the unknown-format rule).

- (a) **(RULED)** `veLY` (ancillary, private, unsafe to copy),
  after IDAT, the header of section 3, a nested PNG as payload; an
  `ImageF32` layer fails `err_format` (the caller converts to 16 bits
  with the scale it chooses); format byte 2 reserved.
- (b) (a), plus format 2 for `ImageF32` now: a deflated little-endian
  F32 HWC tensor with a 12-byte shape header. Keeps a float depth map
  exact, but that layer no longer opens in any tool once extracted, and
  it is code no request needs yet; it can be added later under (a)'s
  reserved byte with no version change.
- (c) Raw tensors for every layer (deflated, no PNG): one format for
  all, but every layer is unreadable outside velo, and the payload
  needs its own bounds instead of reusing the PNG walker and budget.
- (d) Safe to copy (`veLy`): editors keep layers after changing the
  image, so a stale mask survives a crop.

**DEC-AIC-5 where the file's text lives: RULED (a)** (`main` is a sum, so its
`meta` is reachable only through a `match`).

- (a) **(RULED)** `Bundle.meta` is the file's text: decode puts
  every text chunk there and gives `main` an empty `meta`; encode writes
  the union of `main`'s `meta` and `Bundle.meta`, and a key in both with
  different values fails `err_metadata` (never a silent winner).
  `encode_bundle(decode_bundle(x))` is a fixed point after one encode
  (`tEXt`/`zTXt` come back as `iTXt`, `caBX` is dropped).
- (b) No `Bundle.meta`: the file's text is `main`'s `meta`; every reader
  writes a `match` to reach the prompt.
- (c) Both filled with the same text on decode: two copies that can
  drift before an encode.

**DEC-AIC-6 module placement: RULED (a).**

- (a) **(RULED)** In `image`: the bundle is a PNG feature and
  reuses `image`'s errors, bounds and rows; no new import for the user.
- (b) A new stdlib module (working name `aibundle`) importing `image`:
  a smaller `image`, one more module name and doc page.

## 10. Slices

Each: both backends, codegen-parity cases with RELATIVE fixture paths,
`--why-not-native` clean, parity-asan on new shapes, golden unit pins of
the C walker, NEWS, docs/api by prep, new tests nightly at birth behind
the existing `nightly-image` row (its globs gain the new test files),
build-win; naming rows from main.

- **AIC0** this document, landed (docs tier) after the rulings, with
  image-design.md section 9 cut down to a pointer here.
- **AIC1 read**: `velo_png_layers` in
  imagepng.c and its row, `Bundle`, `LayerInfo`, `BundleInfo`,
  `bundle_info`, `decode_bundle`, `decode_layer`, `load_bundle`,
  `err_no_layer`, the section 5 bounds (`max_layers`,
  `max_total_pixels`, the shared text budget, depth 1), and
  `Bundle.provenance` (DEC-AIC-2 (d)). Pins: fixtures written by a
  Python script with Pillow (checked in with the script): no layers,
  three layers of mixed depth and space, a layer before IDAT, a layer of
  an unknown format (skipped, listed), a `caBX`
  fixture; every error (a flood past `max_layers`, a total past the
  budget, a nested bomb ending in `err_memory`, a duplicate name, a bad
  version or flag, a nested layer, a truncated nested PNG with its outer
  offset); `decode_png` of each bundle still answering the main image.
- **AIC2 write** (needs AIC1): `encode_bundle`, `save_bundle`, the
  splice row. Pins: golden bundle bytes; `decode_bundle(encode_bundle
  (b)) == b` for U8/U16 x 1..4 channels x SRGB/LINEAR/DATA layers; Pillow
  opens our bundle and reads its main pixels and text, and the section 6
  Python reader extracts its layers (a 16-bit and an 8-bit gray DATA
  layer; the 24-layer equality is pinned velo to velo; skip 77 without
  Pillow); text past the reader's budget refused on write; an
  `ImageF32` layer failing; a `meta` conflict failing (DEC-AIC-5 (a)).
- **AIC3 schema** (needs AIC2): the `velo:` key
  constants, `a1111_parameters`, `parse_a1111`; pins against A1111 lines
  from the checked-in IM2 fixtures.
- **AIC4 hardening** (needs AIC1; IM4's fuzz smoke is on master): bundle cases in
  the fuzz smoke, DoS census rows for `decode_bundle` / `decode_layer` /
  `load_bundle`, hardening.md 1.3's knobs.
- **Later**: C2PA signing and verifying (DEC-AIC-2's option (a)) as its own epic, if asked;
  F32 layers (DEC-AIC-4 (b)) on request.
