<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Vendored and derived third-party code

One inventory of every piece of third-party code or data in the tree: what it
is, where it came from, under which licence, whether it ships inside an app,
what was changed locally, and how to update it. `LICENSE` is the guide to the
licence of each directory (its "Third-party files" list); the per-directory
`VENDOR.txt` files hold the import record; this file is the index over both.

**The gate.** `spdx_headers` (`tools/check_spdx.sh`) fails when a `skip` row or
a `runtime AND <id>` row of `tools/check_spdx.areas`, or a directory holding a
`VENDOR.txt`, has no `###` heading below that names its path in backticks. A
new vendoring therefore cannot skip this file.

## Vendoring something new

The checklist zlib and stb_image followed. Do all of it in the same commit.

1. Put upstream's files in their own directory, byte for byte, with upstream's
   licence file beside them when upstream ships one.
2. `VENDOR.txt` beside them: upstream URL, version or commit, SHA-256 of the
   archive (or of each file), the licence, the files taken and not taken, what
   is ours, and how to upgrade.
3. `LICENSES/<SPDX-id>.txt` for the licence, and a line in `LICENSE`'s
   "Third-party files" list saying whether a binary must carry a notice.
4. A row in `tools/check_spdx.areas` (`<dir>/ skip`; our own file in the same
   directory, such as a prefix header, gets its own row above it). The same
   `skip` row is the c_query sweep skip: `tools/c_query.py selfcheck` (ctest
   `c_query_sweep`) indexes the code but leaves it out of its layout checks.
5. The gate exclusions, so upstream's bytes are never reformatted or judged by
   our style: clang-format (`.clang-format-ignore`); clang-tidy
   (`.clang-tidy` `ExcludeHeaderFilterRegex`, `tools/tidy_affected.py`, the
   diff-tidy pathspec in `tools/verify.sh` and the two in `.githooks/pre-commit`);
   `tools/check_file_size.sh` and `tools/check_text_eol.py` (`VENDORED`), each
   of which names the directory. `tools/check_comment_hygiene.sh` and
   `tools/check_msvc_hygiene.py` already skip any directory named `vendor/`.
6. A symbol gate when the code is compiled into the runtime: no external
   symbol may leave `libvelo_lib.a` under an upstream name
   (`tools/check_zlib_symbols.sh`, `tools/check_stb_symbols.sh`), so a program
   that links its own copy of the library cannot collide with ours.
7. A `###` row below, with every field of the template.

## Summary

| Code | Upstream | Licence | Ships in an app | Notice to carry |
|---|---|---|---|---|
| zlib 1.4 | zlib.net | Zlib | runtime (when an app compresses) | none asked |
| stb_image 2.34 | github.com/nothings/stb | public domain arm of MIT / Unlicense | runtime (when an app decodes PNG) | none (public domain arm) |
| libsodium 1.0.22 (a subset) | libsodium.org | ISC | runtime (when an app uses `sodium`, `hashlib`'s BLAKE2b or SHA-2, or `secrets`' new rows; no velo surface yet) | yes: `LICENSES/ISC.txt` |
| argparse | github.com/cofyc/argparse | MIT | nowhere (no target compiles it) | n/a |
| Unity | github.com/ThrowTheSwitch/Unity | MIT | tests only | n/a |
| Unicode width table | Unicode Character Database 16.0.0 | Unicode-3.0 | runtime (the `velo` executable and every `tui` app) | yes: `LICENSES/Unicode-3.0.txt` |
| ECB reference rates | ecb.europa.eu | the ECB's reuse terms | tests only | n/a |
| imageops.c (derived from Pillow) | github.com/python-pillow/Pillow | MIT-CMU | runtime | yes (programs importing `image`) |

Runtime means the code is compiled into `velo_core`, `velo_lib` or
`velo_lang_rt` and so into every program that links the part that uses it; the
tool means `velo_lang`, `velo_apps` and the executable only; tests means the
Unity binaries and the system tests, never shipped.

## Vendored sources

### zlib (`src/velo/lib/zlib/`)

- **What:** the deflate / inflate / CRC-32 / Adler-32 core of zlib, behind
  `src/velo/lib/zlibcore.c` and the `zlib` and `gzip` modules
  (docs/zlib-design.md section 2).
- **Upstream:** https://zlib.net/zlib-1.4.tar.gz
- **Version, hash:** 1.4; archive SHA-256
  `02dd159783677a749c04adbdd02b55b8a2bcc7e054f51b76b549199a916ad584`
  (from `VENDOR.txt`). `LICENSE` here is upstream's, SHA-256
  `e32ff4e00d9d94930537635291da39e7e612703334bf6fde8c7f1686fe8a45a2`.
- **Licence:** Zlib, `LICENSES/Zlib.txt`; upstream's own `LICENSE` beside the
  files.
- **Ships:** runtime. The Zlib licence asks for no notice in a binary.
- **Local changes:** none to upstream's files. Ours: `velo_zprefix.h`
  (renames every external symbol to `velo_z_*`, force-included by
  `src/CMakeLists.txt`, `/W0` on MSVC) and `VENDOR.txt`. Not taken: `gz*.c`,
  `infback.c`, `compress.c`, `uncompr.c`. Excluded from format, tidy,
  file_size, comment_hygiene, msvc_hygiene, text_eol; `spdx_headers` skips it
  (`velo_zprefix.h` is `runtime`).
- **Gate:** `zlib_symbols` (nightly row `nightly-zlib`).
- **Update:** per `src/velo/lib/zlib/VENDOR.txt`: check the new archive's
  SHA-256 against zlib.net, copy the files over, regenerate `velo_zprefix.h`
  from the new `zconf.h`, rebuild, run `zlib_symbols` and the zlib tests
  (golden bytes may change with a new deflate: update them in the same commit,
  with the reason).
- **Record:** [`src/velo/lib/zlib/VENDOR.txt`](../src/velo/lib/zlib/VENDOR.txt)

### stb_image (`src/velo/lib/stb/`)

- **What:** the PNG decoder of the `image` module; one header, built in one
  TU, `src/velo/lib/imagepng.c` (docs/image-design.md section 5, DEC-IMG-12,
  DEC-IMG-13). The PNG writer is ours, over the vendored zlib.
- **Upstream:** https://github.com/nothings/stb, `stb_image.h`, master
  `6b5799ba`.
- **Version, hash:** v2.34; SHA-256
  `dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020`.
- **Licence:** dual MIT / public domain at the user's choice; velo takes the
  public-domain arm, `LICENSES/Unlicense.txt` (SPDX `Unlicense`).
- **Ships:** runtime, in a program that decodes PNG. The public-domain arm asks
  for no notice.
- **Local changes:** none to the file. Built with `STB_IMAGE_STATIC` (every
  function static, no symbol leaves the object), `STBI_ONLY_PNG`,
  `STBI_NO_STDIO`, `STBI_NO_LINEAR`, `STBI_NO_HDR`, `STBI_MAX_DIMENSIONS (1 << 24)` and `STBI_MALLOC` /
  `STBI_REALLOC_SIZED` / `STBI_FREE` routed to the decode's memory budget.
  Excluded from the same gates as zlib; `spdx_headers` skips it.
- **Gate:** `stb_symbols` (nightly row `nightly-image`).
- **Update:** per `src/velo/lib/stb/VENDOR.txt`: download `stb_image.h`, check
  its SHA-256, copy it over, update version and hash, rebuild, run
  `test_imagepng`, `test_lang_codegen_image_png`, `image_png_pillow` and
  `stb_symbols` (and the image fuzz smoke once it exists).
- **Record:** [`src/velo/lib/stb/VENDOR.txt`](../src/velo/lib/stb/VENDOR.txt)

### libsodium (`src/velo/lib/sodium/`)

- **What:** the subset of libsodium the `sodium` module's v1 needs (AEAD,
  secretbox, box and sealed box, X-Wing, Ed25519, Argon2id, kdf, kx,
  secretstream, BLAKE2b, SHA-2) and what those rest on: 98 `.c` files and the
  134 headers they include, at their paths under the release's
  `src/libsodium/` (docs/sodium-design.md section 2, DEC-SODIUM-1 (a)). velo's
  door is `src/velo/lib/sodiumcore.c` (`velo/sodiumcore.h`), which points
  libsodium's randombytes at `velo_os_random_bytes` (DEC-SODIUM-11).
- **Upstream:**
  https://download.libsodium.org/libsodium/releases/libsodium-1.0.22.tar.gz
- **Version, hash:** 1.0.22 (2026-04-09); archive SHA-256
  `adbdd8f16149e81ac6078a03aca6fc03b592b89ef7b5ed83841c086191be3349`, its
  minisign signature checked against libsodium's published key (both in
  `VENDOR.txt`). `LICENSE` here is upstream's, SHA-256
  `508a76d186356c0dd807a670ef510964f8724557024796a2c426c6c0e19ab683`.
- **Licence:** ISC, `LICENSES/ISC.txt`; upstream's own `LICENSE` beside the
  files.
- **Ships:** runtime, in a program that calls libsodium (none yet: the velo
  surface starts at the design's S3). ISC asks that the copyright and
  permission notice appear in all copies, so a distributed binary holding it
  carries `LICENSES/ISC.txt`.
- **Local changes:** none to upstream's files. Ours: `velo_sodium_config.h`
  (the per-platform macro table configure would write: gcc and clang on
  Linux, macOS and MinGW; MSVC configures itself in upstream's
  `private/common.h`), `velo_sodium_prefix.h` (renames every external symbol
  `velo_sodium_*`, generated by `tools/sodium_symbols.sh prefix`), both
  force-included by `src/CMakeLists.txt` with `-fno-strict-aliasing
  -fno-strict-overflow -w` (MSVC `/W0`), and `VENDOR.txt`, which lists the
  sources. Not taken: the rest of the release, its two x86-64 assembly files
  among them (`HAVE_AMD64_ASM` stays undefined). `.gitignore` re-admits
  `sodium/core.c` and `include/sodium/core.h` past its core-dump rule.
  Excluded from format, tidy, file_size, comment_hygiene, msvc_hygiene,
  text_eol; `spdx_headers` skips it (the two headers of ours are `runtime`),
  and so does the c_query selfcheck.
- **Gate:** `sodium_symbols` (`tools/sodium_symbols.sh check`) and
  `sodium_upstream` (`tools/sodium_upstream.cmake`, through
  `tools/sodium_upstream.sh` on POSIX: fetches the release at the pinned hash,
  holds every vendored file to its bytes and the set to the release's closure
  (`tools/sodium_vendor.py check`, where Python is at hand), and runs 60 of
  upstream's tests against the archive the build made; `sodium_upstream_win`
  the same under wine), nightly rows `nightly-sodium` and `nightly-sodium-win`
  (no globs, like the wine gates).
- **Update:** per `src/velo/lib/sodium/VENDOR.txt`: check the new release's
  signature, `python3 tools/sodium_vendor.py copy` it over the old files,
  regenerate the prefix header from Linux x86-64 and macOS arm64 builds,
  compare the macro table with the release's `build.zig`, and run
  `sodium_symbols`, `sodium_upstream` (and `_win`) and `test_sodiumcore` on
  every platform, MSVC included.
- **Record:**
  [`src/velo/lib/sodium/VENDOR.txt`](../src/velo/lib/sodium/VENDOR.txt)

### argparse (`include/vendor/argparse/`)

- **What:** Yecheng Fu's C argument parser (`argparse.c`, `argparse.h`).
  No target of this tree compiles or includes it today (the `argparse` name in
  the language's tests is the velo stdlib module of that name, unrelated).
- **Upstream:** https://github.com/cofyc/argparse. No version or commit is
  recorded, and there is no `VENDOR.txt`.
- **Hash (of the files in the tree, 2026-12-11; not an import record):**
  `argparse.c` `5045a20562e22363339c11692cda0cbf641c8921f22babfbf119ec068a21244d`,
  `argparse.h` `9fc67e55d911f51b5d82a969f0796ed44699695905bbda2e3a1047cda8160025`,
  `LICENSE` `b0d8a0bf3f08168138be5b10746acf1d7e2d82661ae043b8e1142b0696415cee`.
- **Licence:** MIT, upstream's own `LICENSE` beside the files (Copyright
  2012-2013 Yecheng Fu). No copy under `LICENSES/`.
- **Ships:** nowhere. Were it ever compiled into the runtime, the MIT notice
  would have to travel with the binaries.
- **Local changes:** none known. Excluded from comment_hygiene and
  msvc_hygiene by its `vendor/` path; file_size judges it (it is small) and
  text_eol does not scan `include/vendor/`; `spdx_headers` skips it. Do not
  edit it: no formatter exclusion names it.
- **Update:** replace the three files from upstream, record the commit and
  hashes in a new `VENDOR.txt`. Better, delete the directory (and its rows in
  `tools/check_spdx.areas`, `LICENSE` and here) while nothing uses it.

### Unity (`tests/vendor/`)

- **What:** the Unity test framework (`unity.c`, `unity.h`,
  `unity_internals.h`), built as the `unity` library of `tests/CMakeLists.txt`.
- **Upstream:** https://github.com/ThrowTheSwitch/Unity. Imported 2026-06-04
  ("Add unity test framework"); the files say version 2.6.3
  (`UNITY_VERSION_*`), Copyright 2007-26 Mike Karlesky, Mark VanderVoord and
  Greg Williams. No commit is recorded, and there is no `VENDOR.txt`.
- **Hash (of the files in the tree, 2026-12-11; not an import record):**
  `unity.c` `708b94f082882fae0ab4af5936925d40950a08a36ce445edbd21b784195f7715`,
  `unity.h` `00cb1e34f1b2c90c2b09ef33cbb4efce3376b3fdbf246a6bfd79edf979b6a0c1`,
  `unity_internals.h`
  `65916eee5dd782960d9fe6f47e78c942bded871d2db486f37a19665daddc57d2`.
- **Licence:** MIT (`SPDX-License-Identifier: MIT` in each file). No separate
  licence file; `tests/LICENSE` is the GPL text for the tests around it.
- **Ships:** tests only; no app, no `velo` binary.
- **Local changes:** none known. Excluded from tidy (`.clang-tidy`),
  file_size, comment_hygiene and msvc_hygiene; `spdx_headers` skips it.
- **Update:** copy the three files from a Unity release, check that the
  tests still build and pass, and add a `VENDOR.txt` recording the release and
  the hashes.

## Data derived from third-party data

### Unicode width table (`src/velo/lib/term_width_ranges.inc`)

- **What:** the display-width ranges behind `velo_term_width` (docs/tui-design.md,
  "Unicode width"). Generated, not copied: `tools/gen_term_width.py` writes it
  from the Unicode Character Database that its Python carries
  (`unicodedata`), here UCD 16.0.0.
- **Upstream:** https://www.unicode.org/ (the Unicode Character Database).
- **Hash:** SHA-256 of the checked-in file
  `1b4a591b57447b6f82a02203fe7ad95e98186b9116abfc1a3fd8e2fd9a795d6f`
  (2026-12-11).
- **Licence:** the runtime licence AND Unicode-3.0 (`LICENSES/Unicode-3.0.txt`;
  the notice is also the file's header). `check_spdx.areas` row
  `runtime AND Unicode-3.0`.
- **Ships:** runtime. It is linked into the `velo` executable and into every
  program that imports `tui` or links `velo_term_width` /
  `velo_term_text_width`. **A distribution of any of them carries the Unicode
  copyright and permission notice** with its copies or in its documentation
  (`LICENSE`, "Unicode-3.0").
- **Local changes:** it is our own generator's output over the data; the
  gate `term_width_fresh` holds the file equal to what the generator writes.
- **Update:** run `tools/gen_term_width.py > src/velo/lib/term_width_ranges.inc`
  with a Python carrying the newer Unicode; the header then names the new
  version.

### ECB reference rates (`tests/system/fixtures/xml/`)

- **What:** two files of the European Central Bank's euro foreign exchange
  reference rates, test data for the xml acceptance rows.
- **Upstream:**
  https://www.ecb.europa.eu/stats/eurofxref/eurofxref-daily.xml and
  https://www.ecb.europa.eu/stats/eurofxref/eurofxref-hist-90d.xml, fetched
  2026-12-02, unchanged.
- **Licence:** the ECB permits reuse of its statistics when the source is
  acknowledged; the files keep those terms, not the licence of the tests
  around them (its `README` says so). `check_spdx.areas` row `skip`.
- **Ships:** tests only.
- **Update:** fetch again and replace; a changed file needs the xml rows'
  expectations updated with it.
- **Record:** [`tests/system/fixtures/xml/README`](../tests/system/fixtures/xml/README)

## Derived code

### imageops.c, after Pillow (`src/velo/lib/imageops.c`)

Landed with IM3 (gitea #1653, 5e4a49574); user ruling DEC-IMG-15 (a), 2026-12-11,
recorded in docs/image-design.md section 4.

- **What:** the resize and convert kernels of the `image` module follow
  Pillow's `Resample.c` (filter support, coefficient precomputation) and
  `Convert.c` (mode conversion), written by us in C, not copied.
- **Upstream:** https://github.com/python-pillow/Pillow (`src/libImaging/`).
- **Licence:** MIT-CMU (SPDX; Pillow's HPND-style notice, naming Secret Labs
  AB, Fredrik Lundh, Jeffrey A. Clark and contributors, verbatim in
  `LICENSES/MIT-CMU.txt`; `LICENSE` names the file). The notice travels with the file and with any binary
  holding the code.
- **Ships:** runtime (`velo_lib`, a static archive member): in the velo
  executable and any program that imports `image`.
- **Update:** none (not vendored). A change that follows Pillow more closely
  is reviewed against the notice it carries.

## Fetched, never vendored

Three test suites are downloaded at a pinned version and checked against a
pinned SHA-256 into the scratch area, never into the tree; nothing of them is
shipped.

- **toml-test** v2.2.0 (MIT), `tools/toml_conformance.sh`.
- **csv-spectrum** at commit `d30e80f8b99d2eecb3778f1d7b9ed1cb425502ec`
  (BSD-2-Clause by its `package.json`), `tools/csv_spectrum.sh`.
- **libsodium 1.0.22's tests** (ISC), from the release the subset above was
  taken from, `tools/sodium_upstream.cmake` (cached under the scratch area,
  or the build directory on MSVC).

## Not code of ours, not in the tree

Libraries a build links from the system (SQLite, libffi, OpenSSL, libpq,
CBLAS) are dependencies, not vendored code; their notices belong to whoever
distributes the binary that links them.
