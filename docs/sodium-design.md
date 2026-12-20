<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# sodium: modern, misuse-resistant cryptography over libsodium (gitea #2171)

## Current state (2026-12-12): COMPLETE for v1 (S9 landed); S5 deferred to 0.1.6

**S9:** the DoS census rows F25-F27 (docs/dos-census.md 2.6), the
hardening rows (docs/hardening.md 1.3: opens, secretstream with no total
cap, hashing), `bench/sodium/` (X25519, Argon2id, XChaCha20-Poly1305 vs
PyNaCl; launcher `bench_sodium`, ctest `bench_sodium_runs`, nightly),
the user doc's last pass. Bench numbers PENDING an idle box
(`tools/bench_report.sh`). The profile column is P2's (DEC-SODIUM-15).

**S8:** `encryptor(key)` / `decryptor(key, header)`, `Encryptor.push`
(`final=`, `rekey=`, `ad=`), `Decryptor.pull` (`ad=`) and `finish()`
(`err_truncated`); a stream's state is SENSITIVE and MOVE-ONLY (any
copy takes it over, the source FAULTS at its next use; both array copies
honour the mark) and is never used in place; a chunk after
FINAL fails `err_forged` rather than faulting (5.9). Pins
196_sodium_stream.velo, a PyNaCl stream in C, the oracle both ways.

**S6:** `hashlib` BLAKE2b, SHA-256/512, `_hex` twins, a streaming
`@nocopy` `Hasher`; `sodium.generichash` (`hashliblang.c`, section 6).
Then DEC-SODIUM-17: `Hasher.wipe()`, a `SecretKey`-keyed `generichash`
and `GenericHasher` (R254). Pins 195_sodium_hashlib.velo.

**Rulings 2026-12-12:** DEC-SODIUM-10's `needs_rehash` reading
CONFIRMED; DEC-SODIUM-14: S5 (X-Wing, `seal_pq`) DEFERRED to 0.1.6
(gitea #2198), its code stays in the subset; DEC-SODIUM-15: S9's profile
column moves to profile P2 (gitea #2030), S9 does the rest; DEC-SODIUM-16
(a): a stream's state moves on copy (4.1); DEC-SODIUM-17 (above).

**S7:** Argon2id `hash_password` / `verify_password` (stored-hash caps,
`err_too_costly`) / `needs_rehash`, `derive_key_from_password`, `KdfKey`;
the first OFFLOAD rows over declared arguments, parked at park sites
(`sodiumlang_derive.c`, 5.6, 5.7). Pins 194_sodium_password.velo.

**S1-S4:** the vendored library (gates `sodium_symbols`,
`sodium_upstream`); sensitive arena spans and the VM's marked `Array`;
`SecretKey`, AEAD, `secretbox`, signatures over one op runner
(`velo_sodiumlang_plan`/`_run`); box, sealed box, kx (a small-order or
non-canonical public key refused at import, `err_bad_key`); `secrets`;
`docs/lang/sodium.md`; tests born nightly (`nightly-sodium-*`). Rulings
(section 12): DEC-SODIUM-1..5, 7..11, 16 (a), 6 (b), 12 (c), 13 (b), 14,
15, 17; names R250..R252 (docs/lang/naming-rulings-2.md).

**The design in one paragraph.** One stdlib module, `sodium`, ordinary
velo on both backends over one C core: the real libsodium 1.0.22,
VENDORED as a 98-file subset (DEC-SODIUM-1), compiled into `velo_lib`
with every symbol renamed `velo_sodium_*`, reached through module-scoped
`@native` rows in `velo_lang_rt` (no libffi), the zlib shape. The API is
built so the easy call is the safe one: a distinct TYPE per key kind (a
signing key cannot be passed where a box key is wanted, a public key
where a secret one is), nonces chosen inside the call with no nonce
parameter anywhere, every check a `T ! CryptoError` the checker will not
let you drop, secret keys `@nocopy`, never printed, wiped when they die
(DEC-SODIUM-5), password hashing run off the scheduler (DEC-SODIUM-9)
and bounded against a hostile stored hash (DEC-SODIUM-10). Randomness
and the constant-time compare go to `secrets` (DEC-SODIUM-11).

**What v1 covers (section 5).** Secret-key AEAD (XChaCha20-Poly1305) and
`secretbox` (XSalsa20-Poly1305, PyNaCl's `SecretBox` bytes), public-key
`box` and sealed box (NaCl's wire format, so PyNaCl and Go read it), Ed25519
signatures (detached and combined), Argon2id password hashing, `kdf`
subkeys, `kx` session keys, `secretstream` (chunked AEAD for large data),
BLAKE2b and SHA-256/512 in `hashlib` with `sodium.generichash` over
them, `secrets.token_bytes`, `token_hex` and `compare_digest`.

**Measured (section 13).** About 335 KB of text (X-Wing included), 620
global symbols. **Next:** S5 (X-Wing) in 0.1.6 (gitea #2198) and the
profile column in P2 (gitea #2030); read section 12, then 5.10 or 8.

## 1. Scope, and what other libraries teach

**In scope.** The libsodium high-level primitives a program needs to
store a password, encrypt a file or a message for a key or a person,
sign and verify, derive keys, agree on session keys, and hash with a key;
on both backends, Linux, macOS, MinGW and MSVC.

**Out of scope.** TLS (stays `tls`, OpenSSL); certificates, X.509, PEM;
a file format of our own (age's is a candidate later, section 5.11);
hardware tokens; anything not in libsodium.

| Library | Shape | Copy | Avoid |
|---|---|---|---|
| libsodium C (`crypto_box_easy`, `crypto_secretbox_easy`, `crypto_aead_*`, `crypto_sign_*`, `crypto_pwhash_str*`, `crypto_kdf_*`, `crypto_kx_*`, `crypto_secretstream_*`) | the primitive choices are already the safe ones; `_easy` combined formats; `pwhash_str` self-describing strings | the primitives, the combined formats, `secretstream`'s tags, `pwhash_str_needs_rehash` | caller-supplied nonces, raw `unsigned char *` keys of any kind, `int` results that a caller can ignore, `sodium_misuse()` aborting the process |
| PyNaCl (`nacl.public.PrivateKey/PublicKey/Box/SealedBox`, `nacl.secret.SecretBox`, `nacl.signing.SigningKey/VerifyKey`, `nacl.pwhash.argon2id`) | key classes, `generate()`, the nonce prepended when you pass none, exceptions on failure | typed keys, `generate()`, nonce-prepended output, the 32-byte seed as the signing key's bytes | an optional `nonce=` that invites reuse; `PrivateKey` says nothing about its purpose; keys print their bytes through `encode()` helpers and are never wiped; exceptions a caller can forget to catch |
| Go `x/crypto/nacl/{box,secretbox,sign}`, `crypto/ed25519` | functions over `*[32]byte` arrays; the caller passes the nonce; `Open` returns `(msg, ok bool)` | fixed-size key types; `ed25519.NewKeyFromSeed` | the nonce parameter on every call; a bool a caller can drop |
| Rust sodiumoxide / dryoc | newtype per key (`box_::SecretKey`, `sign::SecretKey`), `Zeroize` on `Drop`, `Result` returns; dryoc's `protected` memory (mlock, guard pages) | a type per key, wipe on drop, results that must be used | sodiumoxide's per-module free functions with nonce arguments; dryoc's breadth (every primitive at every level) |
| age (filippo.io/age) | recipients and identities; no algorithm choices; X25519 + ChaCha20-Poly1305 STREAM | one way to do each thing; streaming by default for files | its own format (not v1) |

What makes an API good here, in order: (1) the first call a programmer
writes is safe without reading a manual: no nonce, no algorithm choice,
no length to get right; (2) mistakes are compile errors where the type
system can see them (key kinds, public vs secret, an ignored failure);
(3) what remains is a value, never a crash and never a silent `False`;
(4) secrets do not leak by printing, copying, comparing or outliving
their use; (5) the bytes interoperate with PyNaCl, Go and libsodium so a
velo program can talk to the rest of the world.

## 2. The provider (DEC-SODIUM-1)

**libsodium 1.0.22**, released 2026-04-09 (1.0.21 added ipcrypt and
XOF, 1.0.22 ML-KEM-768, X-Wing and SHA-3). Licence ISC (Frank Denis,
2013-2026): permissive, compatible with the runtime's LGPL and the
tool's GPL; it asks that the copyright and permission notice "appear in
all copies", which velo treats as Pillow's MIT-CMU notice is treated: it
travels with any binary holding the code (`LICENSES/ISC.txt`, a line in
`LICENSE`, `docs/vendor.md`).

| | vendored subset (ruled, DEC-SODIUM-1 (a)) | vendored whole tree | system libsodium, vendored only on Windows | system only |
|---|---|---|---|---|
| Size in tree | 95 `.c` (21k lines) + the headers they include (at most 8k) | 309 files, 50k lines | the subset again for Windows | none |
| Windows / MSVC | yes (upstream supports MSVC; MinGW measured) | yes | yes, a second configuration | no system package; vcpkg only |
| Same bytes on every box | yes | yes | no (Debian ships 1.0.18, from 2019) | no |
| Always present (VM and every app) | yes | yes | depends on the box | depends |
| Upgrade | a script re-derives the subset (section 13) | copy | two | the distro's |

**Building without autoconf.** libsodium's configure only produces `-D`
macros. velo's CMake gives the sodium target one macro table per
platform, after upstream's own `build.zig` (which does the same):
`CONFIGURED`, `NATIVE_LITTLE_ENDIAN`, `HAVE_TI_MODE` (not MSVC),
`HAVE_GCC_MEMORY_FENCES` (the decrypt paths' speculation fence; without
it or C11 fences the fence compiles to nothing), the OS rows
(`HAVE_SYSCONF`, `HAVE_MMAP`, `HAVE_MLOCK`, `HAVE_MPROTECT`,
`HAVE_POSIX_MEMALIGN`, `HAVE_GETRANDOM` / `HAVE_ARC4RANDOM`...), the
intrinsics rows (`HAVE_CPUID`, `HAVE_{MM,EMM,PMM,TMM,SMM,AVX,AVX2,AVX512F,WMM}INTRIN_H`,
`HAVE_RDRAND`; `HAVE_ARMCRYPTO` on arm64), and `SODIUM_STATIC` on
Windows. MSVC is configured inside libsodium's headers
(`#ifdef _MSC_VER` in `private/common.h`) plus upstream's pre-generated
`builds/msvc/version.h`. Flags the target must carry, as configure does:
`-fno-strict-aliasing -fno-strict-overflow` (gcc/clang), `/W0` (MSVC, as
zlib). The SIMD variants select their instruction set by `#pragma GCC
target` / `#pragma clang attribute`, so no per-file `-m` flag is needed
(measured with gcc).

**No assembly.** Two `.S` files exist (X25519 `sandy2x`, Salsa20
`xmm6`), x86-64 GNU assembler only. Leaving `HAVE_AMD64_ASM` undefined
selects the C paths everywhere (`ref10` X25519, the SSE2/AVX2 C Salsa20),
one configuration for all four toolchains and no assembler symbols to
prefix. The cost is X25519 speed only (a box or kx per message, not per
byte); measured later, section 11's S9. The AVX, AVX2 and AVX-512
dispatch needs XCR0, which `runtime.c` reads only under `HAVE__XGETBV`
(built in on MSVC) or `HAVE_AVX_ASM`, so gcc and clang on x86 compile
that one file with `-mxsave -DHAVE__XGETBV` (`test_sodiumcore` pins it).

**CPU dispatch and constant time.** `sodium_init` probes the CPU once
and picks the best implementation of Argon2, BLAKE2b, Poly1305, X25519,
ChaCha20, Salsa20 and AEGIS; every variant is constant-time by upstream's
design, and the choice is invisible to the program. What vendoring must
not break: (1) the compiler flags above; (2) no LTO across the boundary
(velo does not use LTO); (3) `sodium_memzero`, `sodium_memcmp` and the
verify functions are used as shipped, never reimplemented in velo or in
our C; (4) the code is never edited (the zlib rule): a local change is a
fork of a cryptographic library. A Debug build compiles it at `-O0`,
slower but not less constant-time.

**`--enable-minimal`.** It drops scrypt, the XChaCha20 box and secretbox
variants, ristretto255, `crypto_core_ed25519`, Salsa20/8 and /12,
SipHash-x24 and the batch signature, and keeps everything v1 uses. On a
static link it buys nothing (the linker takes only referenced objects:
the full and the minimal archive linked programs of the same size); the
subset is how the tree stays small.

**Symbols.** The subset exports 620 global symbols, some generic
(`blake2b_init`, `argon2_hash`, `ge25519_add`, `softaes_*`), so a program
that links its own libsodium, or the BLAKE2 or Argon2 reference code,
would collide. As zlib: a generated `velo_sodium_prefix.h`
(`#define crypto_box_easy velo_sodium_crypto_box_easy`, one row per
global the built objects define, written by a script over `nm`),
force-included into every sodium TU and into ours; gate
`sodium_symbols` (no external symbol leaves `libvelo_lib.a` under an
upstream name), the `zlib_symbols` / `stb_symbols` shape.

**`docs/vendor.md`'s checklist, mapped.** (1) `src/velo/lib/sodium/`
holds upstream's subset byte for byte, `LICENSE` beside it; (2)
`VENDOR.txt`: URL, version, tarball SHA-256
`adbdd8f16149e81ac6078a03aca6fc03b592b89ef7b5ed83841c086191be3349`, the
minisign key, the file list and how to re-derive it; (3)
`LICENSES/ISC.txt`, a "Third-party files" line in `LICENSE` (notice:
yes); (4) `check_spdx.areas`: `src/velo/lib/sodium/ skip`, with our
`velo_sodium_prefix.h` and the config header `runtime` rows above it;
(5) the format, tidy, file_size, text_eol exclusions; (6) the symbol
gate; (7) the `###` entry.

## 3. Principles the surface keeps

1. **No nonce parameter on any public call** (DEC-SODIUM-7). Every
   nonce is 24 random bytes (XChaCha20, XSalsa20: random nonces are
   safe at that size), drawn inside the call and prepended to the output.
2. **A type per key kind, and per half of a pair** (DEC-SODIUM-3).
   Passing a `SignPublicKey` to `box` is a type error, not a runtime
   check.
3. **Every check is `T ! CryptoError`** (DEC-SODIUM-8). velo refuses a
   fallible result used as a bare statement (gitea #1453), so
   `sodium.verify(pk, msg, sig)` alone does not compile: the caller
   writes `!`, a `match`, or a deliberate `_ =`. A `bool` would be
   dropped silently, as Go's `ok` often is.
4. **Bytes in, bytes out.** Messages, ciphertexts, signatures, hashes are
   `bytes`; text is `.encode()`d by the caller. Passwords are `str`
   (what a program has) or `bytes`.
5. **Secrets are values you cannot leak by accident** (section 4).
6. **A programmer error is a fault, data from outside is an error.** A
   wrong-length key read from a file is `CryptoError(err_key_length)`; a
   `kdf` context that is not 8 bytes, a subkey size outside 16..64, an
   ops limit under the minimum, are faults naming the rule. `sodium_misuse`
   is never reached: every row checks its lengths first
   (`velo_sodiumlang_plan`), and a row that refuses answers a status or a
   length its velo task turns into a fault. A misuse handler that turns a
   miss inside libsodium into a fault naming the row is not installed yet
   (S3 found no reachable miss; a later row's slice adds it if it needs
   one).
7. **Interoperable bytes.** `box`, `seal`, `sign`, `hash_password`,
   `kdf`, `kx` and `secretstream` produce exactly libsodium's formats, so
   PyNaCl, Go and libsodium read them (section 9's oracle).

## 4. Secret material (DEC-SODIUM-4, DEC-SODIUM-5)

A secret key is a `@nocopy` struct (gitea #2151, R248) whose only field
is private (`_k: Array[U8]`; `_`-prefixed fields are module-private,
gitea #2123, user ruling DEC-PRIV-1 (a); ref-11), so no user module reads, writes
or constructs it except through the module's own doors.

- **Never copied by accident.** `.copy()` of a key, or of any struct,
  sum or protocol value holding one, is a compile error (R248's rule,
  generics included). Assignment aliases, as for every struct.
- **Never printed.** `__str__` answers `SignSecretKey(<secret>)`, so
  `print`, f-strings and `logging` show no byte. There is no `__repr__`
  of the bytes and no `hex()`.
- **Never compared by value.** Struct `==` is identity by default
  (ref-09); secret keys define no `__eq__` and no `__hash__`, so a
  timing comparison of two secrets cannot be written by accident.
  Public keys DO define `__eq__` and `__hash__` (over their bytes, by
  `sodium_memcmp`): a public key is a natural dict key (a peer table).
- **Exported only loudly.** `key.secret_bytes()` (working name) is the
  one way out, for storing a key; it answers an ordinary `bytes` that the
  program then owns, and its docstring says so.
- **Never minted as `bytes`.** Keys are generated, derived and imported
  by rows that WRITE the key's own `Array[U8]` (a `mut` argument, zlib's
  in-place rows), so a secret never passes through an immutable,
  unwipeable `bytes` on its way in. The C side's stack buffers are
  `sodium_memzero`ed before return.
- **Crossing tasks.** A key may be passed to a spawned task or sent on a
  channel (a server's key used by its connection tasks is the common
  case): the deep copy is a second key, under the same wipe rule. A
  `secretstream` state MOVES on copy (section 4.1): a second copy would
  reuse the stream's nonces.
- **Wiped when it dies (DEC-SODIUM-5).** velo has no destructor. Every
  key has `wipe()` (zeroes it; any later use faults "key was wiped"),
  which a `defer:` block calling `key.wipe()` makes scoped. The ruling, (a), adds
  the runtime half: an `Array` can be marked SENSITIVE at creation (only
  `sodium`'s rows do so); the arena records each sensitive span, and the
  arena's release, reset and rewind zero those spans before the memory
  is reused; the VM zeroes a sensitive array when it frees it; a deep
  copy carries the mark. So a key's bytes are wiped when the memory
  holding it is given back, on both backends, at the cost of one runtime
  slice (S2) and a span list per chunk that only sodium fills. That is
  when its loop pass rewinds or its task ends, NOT the moment it is
  dropped: a pass that is not rewound (one that parks or awaits, a
  generator or channel consumer loop) keeps its keys until the task
  ends, so a long-lived task that must erase a key promptly calls
  `wipe()` (S2's adversarial review measured 50 awaited keys alive in
  `main` after their loop).

Honest limits, written into the user doc: a key exported by
`secret_bytes()`, a password `str`, a decrypted plaintext are ordinary
values and are not wiped; Argon2's working blocks are not cleared
(`ARGON2_DEFAULT_FLAGS` 0: POSIX unmaps them, Windows frees them to the
heap as they are); nothing here stops swapping to disk (no
`mlock`), and a core dump holds what memory holds. libsodium's guarded
heap (`sodium_malloc`: guard pages, `mlock`, a canary) is DEC-SODIUM-5
(c).

### 4.1 Move-only arrays (the runtime contract, S8)

A stream's state must exist ONCE: two copies encrypt under the same
nonces. The runtime's answer is a mark on the array, not a rule on the
routes to a copy (a list of routes misses one; cf. vm_cow.inc's note on
the array fence).

- **The mark.** `velo_cgarray_mark_move_only` (emitted C, the
  `VELO_CGARRAY_MOVE_ONLY` bit of `velo__sensitive`) and
  `velo_lang_array_mark_move_only` (VM, `move_only`). Set only by
  `sodium`'s stream init rows, after a successful init, on the stream's
  SENSITIVE state array. A view carries it. Nothing clears it.
- **Which copies MOVE.** Every array copy of each backend is ONE function,
  `velo_cgarray_copy` (and `velo_cgarray_copy__rec`, which calls it) and
  `velo_lang_array_copy`; every crossing reaches it: `.deepcopy()`, a
  spawn argument, a spawned task's result, the emitted C's copy of a
  parking callee's result, a `Chan` send, a capture copy, a List or Dict
  array dup, a `parallel for` body's capture (even one that only reads
  `header()`). Copying a marked array hands its bytes to the copy and
  zeroes the source (the source is cast from `const`: it is always a
  live, writable block, never the OOM singleton, which no init row
  marks). Inside one deep copy the seen-map copies an array reached
  twice ONCE, so one stream never becomes two.
- **Which copies never happen.** A plain call, a struct field, a list
  element, an assignment or a `mut` parameter shares the one array
  (pointer semantics), so the stream does not move and nothing zeroes.
  `.copy()` of an `Encryptor`/`Decryptor` does not compile (`@nocopy`).
- **Where the backends differ, and why it is invisible.** The emitted C
  copies a spawned or parking callee's result where the VM hands back
  the same object; the callee's value is dropped either way, so the
  program sees one live stream on both.
- **A moved-from value.** Its next stream row finds a zeroed header
  (`VELO_SODIUMLANG_MOVED`) and the wrapper FAULTS, the same text on
  both backends: `sodium: push: the stream was handed on (a copy took it
  over: a deepcopy, a spawn, a channel send or a parallel for); a stream
  lives in one place` (`pull`, `finish` alike). A fault is not a
  `CryptoError`; `Domain(isolate=True)` catches it as a `TaskFault` like
  any fault, and nothing revives the dead value.
- **Lambdas and containers.** A lambda shares its captures (no copy);
  spawning one copies them, so the spawn takes the stream. A container
  holding a stream (a struct, a List, a Dict, a tuple) moves it when the
  container is deep-copied, once however often it appears in it.
- **Rewinds and threads.** No rewind restores bytes (a sensitive span is
  zeroed as the arena retreats), so a moved-from state never comes back.
  Every copy runs on the thread that owns the source (the sender at a
  send, the spawner before it publishes the child, the child at its own
  result), and a `parallel for` copies its captures in the parent before
  any child runs, so a move never races the source's use; `push` on a
  captured stream inside a `parallel for` body is refused by the checker
  (a `mut self` call on a capture). Adversarial review probed each at
  `--cores 4` on both backends.
- **Pins.** 196_sodium_stream.velo: `sodium_stream_handed_on` (result,
  parking result, spawn argument: works on both), `sodium_stream_moved_faults`
  (a deep copy takes it), `sodium_stream_stale_copy_faults` (a second
  copy of a handed-on stream is dead, the address-reuse shape); a C test
  that a zeroed state is MOVED. Teeth: with the zeroing neutered in both
  copy functions, the stale copy pushes on both backends.

## 5. The surface (working names; section 10)

One module, `sodium` (DEC-SODIUM-2). Construction by `@staticmethod` on
the type (DEC-SODIUM-4): velo has had `@staticmethod` since DEC-1277-C2
but no stdlib module uses it yet; with ten key types, module tasks
would need about two dozen prefixed names (`box_secret_key_generate`...).

### 5.1 Errors

```velo
error struct CryptoError:
    """Why a cryptographic check or an import failed: `code` is one of the
    `err_*` constants."""
    msg: str
    code: int

const err_forged: int = 1         # authentication failed: wrong key, wrong ad, or tampered
const err_bad_signature: int = 2  # a signature did not verify
const err_key_length: int = 3     # an imported key or seed has the wrong size
const err_bad_key: int = 4        # an imported box or kx public key is of small order
const err_too_short: int = 5      # a ciphertext or signed message shorter than its overhead
const err_password: int = 6       # verify_password: the password does not match
const err_bad_hash: int = 7       # a password hash string is malformed or not Argon2id
const err_too_costly: int = 8     # a stored hash asks for more memory or time than allowed
const err_truncated: int = 9      # a secretstream ended before its FINAL chunk
```

The stdlib's `XError` + `err_*` convention (zlib, image, csv). One
error struct for the module (DEC-SODIUM-8): a caller who only needs
"did it fail" writes one arm; one who cares matches `code`.

### 5.2 Key types

| Type | Size | Made by | Used by |
|---|---|---|---|
| `SecretKey` | 32 | `generate()`, `from_bytes(b)`, `derive_key(...)`, `kx` | `encrypt`, `decrypt`, `secretbox`, `secretbox_open`, `encryptor`, `decryptor` |
| `XWingSecretKey` / `XWingPublicKey` | 32 (the seed) / 1216 | `generate()`, `from_seed(seed)`, `from_bytes(b)`; `.public_key` | `seal_pq`, `seal_pq_open` |
| `BoxSecretKey` / `BoxPublicKey` | 32 / 32 | `generate()`, `from_seed(seed)`, `from_bytes(b)`; `.public_key` | `box`, `box_open`, `seal`, `seal_open` |
| `SignSecretKey` / `SignPublicKey` | 32 (the RFC 8032 seed) / 32 | `generate()`, `from_seed(seed)` (the seed IS the key's bytes; `from_bytes` too, for uniformity with every secret type); `.public_key` | `sign`, `sign_combined`, `verify`, `open_signed` |
| `KxSecretKey` / `KxPublicKey` | 32 / 32 | `generate()`, `from_seed(seed)`, `from_bytes(b)`; `.public_key` | `client_session`, `server_session` |
| `KdfKey` | 32 | `generate()`, `from_bytes(b)` | `derive_key`, `derive_bytes` |

Every secret type: `generate()`, `from_bytes(b) -> T ! CryptoError`,
`secret_bytes() -> bytes`, `wipe()`, `__str__`; every pair's secret half
`.public_key` (`@property`). Every public type: `from_bytes(b) -> T !
CryptoError`, `to_bytes() -> bytes`, `__eq__`, `__hash__`, `__str__`
(`BoxPublicKey(9f2c...e1)`: a public key may be shown). Text forms come
from the existing `bytes.hex()` and the `base64` module, not from new
methods.

The signing key's bytes are the 32-byte seed (RFC 8032's private key,
PyNaCl's `SigningKey.encode()`, Go's `Seed()`), not libsodium's 64-byte
seed-plus-public form; the row expands it. Box and kx keys are both
X25519 but are kept apart (libsodium does too): a key used for two
protocols is a cross-protocol hazard, and the type says which one it
is for.

### 5.3 Secret-key encryption: AEAD and secretbox (DEC-SODIUM-6 (b))

```velo
key = sodium.SecretKey.generate()
ct = sodium.encrypt(key, b"attack at dawn", ad=b"msg-7")   # nonce(24) || ciphertext || tag(16)
pt = sodium.decrypt(key, ct, ad=b"msg-7")!                  # bytes ! CryptoError
```

XChaCha20-Poly1305-IETF. `ad` (associated data, authenticated, not
encrypted; default empty) binds a ciphertext to its context (a record id,
a header). Overhead 40 bytes. `decrypt` answers `err_too_short` for
input under 40 bytes and `err_forged` for any authentication failure,
never which part was wrong.

```velo
ct = sodium.secretbox(key, b"hi")              # nonce(24) || MAC(16) || ciphertext
pt = sodium.secretbox_open(key, ct)!           # bytes ! CryptoError
```

NaCl's `crypto_secretbox_easy` (XSalsa20-Poly1305) with the nonce
prepended: exactly PyNaCl's `SecretBox.encrypt` output, and what Go's
`nacl/secretbox` opens once its caller splits the nonce off. It is for
talking to those programs; it takes no `ad`, and the user doc points new
code at `encrypt`. The same `SecretKey` serves both (32 bytes each), and
the same rules: no nonce parameter, `err_too_short` / `err_forged`.

### 5.4 Public-key encryption: box and sealed box

```velo
alice = sodium.BoxSecretKey.generate()
bob = sodium.BoxSecretKey.generate()
ct = sodium.box(b"hi", to=bob.public_key, sender=alice)              # nonce || MAC || ct
pt = sodium.box_open(ct, sender=alice.public_key, to=bob)!            # bytes ! CryptoError
anon = sodium.seal(b"hi", to=bob.public_key)                          # ephemeral sender
pt2 = sodium.seal_open(anon, to=bob)!
```

`box` is `crypto_box_easy` with the nonce prepended, PyNaCl's
`Box.encrypt` format; `seal` is `crypto_box_seal`, PyNaCl's
`SealedBox`. The keywords are required (`*`): the types already stop a
swap of public and secret, the names stop a swap of two public keys'
roles in a reader's head. A precomputed shared key for many messages
between one pair (`crypto_box_beforenm`) is later work.

**Small-order keys are refused at import (S4).** libsodium's X25519
refuses a public key of small order (its shared secret would not depend
on the secret key) only when a box or session is computed, which would
make `box`, `seal` and both session tasks fallible. Instead
`BoxPublicKey.from_bytes` and `KxPublicKey.from_bytes` run X25519 with a
fixed scalar and answer `err_bad_key` when it refuses: for a clamped scalar
(a multiple of the cofactor) the refusal does not depend on the scalar,
and `.public_key` (a clamped scalar times the base point) never has small
order. The import also refuses a second encoding of a point (bit 255
set, or u >= 2^255 - 19, which X25519 reads as the same point): it would
compare unequal to the key's own bytes, and a sealed box and kx hash the
raw bytes, so a seal to it would not open and its kx keys would not match.
Every public key that exists can be used, so `box` and `seal`
answer `bytes`, and a refusal inside them is a fault (a broken invariant,
not data). `box_open` fails only `err_too_short` / `err_forged`. NaCl's
box authenticates the PAIR, not the direction (one shared key): the
sender can reopen its own box, and the recipient could write one that
opens as the sender's; the user doc says so.

### 5.5 Signatures

```velo
sk = sodium.SignSecretKey.generate()
sig = sodium.sign(sk, msg)                     # 64 bytes, detached
sodium.verify(sk.public_key, msg, sig)!        # None ! CryptoError
signed = sodium.sign_combined(sk, msg)         # sig || msg
msg2 = sodium.open_signed(sk.public_key, signed)!
```

Ed25519, deterministic (a signature is a pure function of key and
message, so parity and golden tests can pin it).

### 5.6 Password hashing (DEC-SODIUM-9, -10)

```velo
h = sodium.hash_password("correct horse")                     # "$argon2id$v=19$m=65536,t=2,p=1$..."
sodium.verify_password(h, attempt)!                           # None ! CryptoError (err_password)
if sodium.needs_rehash(h): ...
key = sodium.derive_key_from_password(pw, salt, ops=3, memory=268435456)   # SecretKey
```

Argon2id. `hash_password(pw, *, strength=Strength.INTERACTIVE)`;
`Strength` is libsodium's three presets, `INTERACTIVE` (64 MiB, t=2,
36 ms measured on super), `MODERATE` (256 MiB, t=3, 0.2 s), `SENSITIVE`
(1 GiB, t=4). The string carries its own parameters, so `verify_password`
never needs them; it parses `m`, `t`, `p` first and answers
`err_too_costly` for a stored hash beyond `max_memory=` / `max_ops=`
(section 8) before Argon2 allocates anything. `derive_key_from_password`
(raw `crypto_pwhash`, 16-byte salt) takes its limits EXPLICITLY with no
default: its output must not change when a default or a profile moves.
`hash_password`, `verify_password` and `derive_key_from_password` run
on the offload pool, the calling task parked (DEC-SODIUM-9);
`needs_rehash` only parses the string. It answers a plain `bool`, True
for a malformed hash or one over the caps as for one made at another
strength: `verify_password` is the refuser, and the rehash path runs only
after it succeeded (S7's reading of DEC-SODIUM-10 (a), confirmed by the
user 2026-12-12).

### 5.7 Key derivation

```velo
master = sodium.KdfKey.generate()
k1 = sodium.derive_key(master, 1, "messages")          # SecretKey; context exactly 8 bytes
raw = sodium.derive_bytes(master, 2, "messages", 48)   # bytes, 16..64
```

`crypto_kdf_derive_from_key` (BLAKE2b keyed, the id as salt, the context
as personalisation). A context of other than 8 bytes is a fault (it is a
program constant, not data).

### 5.8 Key exchange

```velo
c = sodium.KxSecretKey.generate()
keys = sodium.client_session(c, server_pk)     # Session
# keys.rx: SecretKey, keys.tx: SecretKey (@nocopy struct Session)
```

`crypto_kx_*`: both sides end with a receive key and a transmit key, the
client's `tx` the server's `rx`. Answers `SecretKey`s, so they go
straight into `encrypt` or `encryptor`. `client_session(key, server)` and
`server_session(key, client)` answer a plain `Session` (S4): the
`err_bad_key` case moved to `KxPublicKey.from_bytes` (5.4).

### 5.9 Streams: secretstream

```velo
enc = sodium.encryptor(key)                       # @nocopy Encryptor
out.write(enc.header())                           # 24 bytes, first
for chunk in chunks:
    out.write(enc.push(chunk))                    # chunk + 17 bytes
out.write(enc.push(last, final=True))
dec = sodium.decryptor(key, header)!              # Decryptor ! CryptoError
pt = dec.pull(c)!                                 # bytes ! CryptoError
dec.finish()!                                     # err_truncated unless FINAL was seen
```

`crypto_secretstream_xchacha20poly1305`: chunk order, truncation and
reordering are all detected. The 52-byte state lives in the struct's
private SENSITIVE `Array[U8]` (88 bytes: magic, kind, a FINAL flag, then
libsodium's state; `sodiumlang_stream.c`). It holds no pointer, so a
copy is memory-safe but REUSES NONCES, hence `@nocopy` and the
moved-state fault of section 4. S8 first recorded the array's own
address and refused a state elsewhere; review found it unsound (a copy
can land at a freed original's address and pass) and divergent (the
emitted C copies a spawned or parking callee's result, the VM hands the
same object back). What landed is MOVE ON COPY: the init rows mark the
array move-only (`velo_cgarray_mark_move_only`,
`velo_lang_array_mark_move_only`), and the ONE array copy of each backend
(`velo_cgarray_copy`, `velo_lang_array_copy`, which every crossing and
`.deepcopy()` reaches) hands such an array's bytes to the copy and
zeroes the source. Two live copies never exist whatever route copied;
a stream handed on whole (a result, a spawn argument) works on both
backends; the source's next use finds zeros and FAULTS ("the stream was
handed on"). A FINAL chunk, pushed or pulled, wipes libsodium's state.
As in `hashlib`, a row copies
the state out, works on the copy, writes it back only on success and
zeroes the copy, so a failed `pull` leaves the stream where it was. A
`push` after `final=True` FAULTS (the program's mistake). A `pull` after
the FINAL chunk is NOT a fault, as first written here: the chunk comes
from the wire, so a hostile sender could end the program; it fails
`err_forged` ("a chunk came after the stream's final chunk"), S8. A
chunk under 17 bytes fails `err_too_short`, a header that is not 24 bytes
`err_too_short` at `decryptor`. The framing of chunk lengths on a byte
stream is the caller's (or a later `sodium` file helper's): chunks carry
no length of their own. Rekeying (`TAG_REKEY`) and `ad=` per chunk are
keyword arguments of `push` (`rekey=`, `ad=`; S8 amends R250 with the
first); a pulled `TAG_PUSH` or `TAG_REKEY` chunk is an ordinary one
(libsodium rekeys itself). Pins: 196_sodium_stream.velo, the C test over
a PyNaCl stream, the oracle both ways.

### 5.10 Post-quantum sealed box: X-Wing (DEC-SODIUM-13 (b)), DEFERRED

**Not in v1 (DEC-SODIUM-14, 2026-12-12): deferred to 0.1.6, gitea #2198.**
The seal below is velo's own format with no oracle to hold it to; it
waits for HPKE with X-Wing to settle, and then takes that format. The
X-Wing, ML-KEM-768 and SHA-3 code stays in the vendored subset (section
2); no row or name of it ships. The design as it stood:


```velo
me = sodium.XWingSecretKey.generate()
ct = sodium.seal_pq(b"hi", to=me.public_key)   # kem_ct(1120) || nonce(24) || ciphertext || tag(16)
pt = sodium.seal_pq_open(ct, to=me)!           # bytes ! CryptoError
```

X-Wing (libsodium 1.0.22's `crypto_kem_xwing_*`, the IETF draft's hybrid
of ML-KEM-768 and X25519; libsodium calls it the recommended KEM)
secures a sealed box against a future quantum adversary as long as
EITHER half holds. libsodium offers the KEM, not a sealed box, so the
seal is velo's composition, written down here once: encapsulate to the
recipient's public key, giving a KEM ciphertext `c` and a 32-byte shared
secret `ss`; encrypt the message with XChaCha20-Poly1305 under key `ss`,
a random nonce, and associated data `c || recipient public key` (binding
the box to its recipient, as `crypto_box_seal` does); the output is
`c || nonce || aead`. `ss` is wiped before return. Overhead 1160 bytes;
the public key is 1216 bytes, the secret key its 32-byte seed. Opening
answers `err_too_short` under 1160 bytes and `err_forged` for any
failure (ML-KEM decapsulation never fails, it answers an unrelated key on
a bad `c`, so the AEAD is the only check). There is no external format
to interoperate with yet (HPKE with X-Wing is a draft), so the tests pin
it by known answers through the C entry points
(`crypto_kem_xwing_seed_keypair` and `crypto_kem_xwing_enc_deterministic`
fix every random input) rather than by an oracle library; the KEM itself
is held to the draft's vectors by upstream's `kem_xwing` test. The name
`seal_pq` says what it adds over `seal`; it may move under an HPKE name
when that standard settles.

### 5.11 Later

The X-Wing sealed box (section 5.10, gitea #2198, 0.1.6). A file format
(age's, or `secretstream` framed with lengths) once a program needs one; `box` precomputation; HMAC (`crypto_auth`) in a
future `hmac` module; Ed25519 to X25519 key conversion; the raw KEM
(`encapsulate` / `decapsulate`) and ML-KEM-768 alone; SHA-3 and the XOFs
in `hashlib` (the code is already in the subset: X-Wing needs it).

## 6. Neighbours: `hashlib`, `secrets`, `random`, `tls`

- **`hashlib` and `sodium.generichash` (DEC-SODIUM-12 (c)).** `hashlib`
  is today pure-velo SHA-1 (`sha1`, `sha1_hex`). It gains, over the
  vendored C: `blake2b(data, *, digest_size=64, key=b"", salt=b"",
  person=b"")` (Python's names and default size), `sha256`, `sha512` and
  their `_hex` twins, and a streaming `Hasher` made by
  `blake2b_hasher(...)` (the same keywords), `sha256_hasher()` and
  `sha512_hasher()`, with `update(data)`, `digest()` and `hexdigest()`.
  A `Hasher`'s state is a fixed-size block in a private `Array[U8]`
  (BLAKE2b 384 bytes, SHA-256 104, SHA-512 208), minted SENSITIVE: a
  keyed BLAKE2b state holds its key. velo's `.copy()` is shallow
  (ref-12), so a copy would share that array and two hashes would
  advance each other: `Hasher` is `@nocopy`, and Python's common-prefix
  fork is `.deepcopy()`, safe here because the state holds no pointer (no
  self-address guard needed). The alignment BLAKE2b's state wants
  (`CRYPTO_ALIGN(64)`) is not asked of the array: every row copies the
  bytes into a local state union aligned for it, works there, copies the
  result back and zeroes the copy (S6; a C test runs a state one byte past
  a 64-byte boundary; UBSan's alignment check is the teeth). The rows
  check a state's size and, for BLAKE2b, that its buffer index is inside
  its buffer and it is not finalised (libsodium trusts both: a forged
  index is a write past the buffer); past that they trust a state only
  `hashlib`'s private field can hold. `Hasher.wipe()` zeroes the
  state now (DEC-SODIUM-17); otherwise it is zeroed when its memory is
  given back (section 4's rule).
  `digest()` finishes a copy, so feeding may go on after it, as in
  Python. A parameter out of range FAULTS (Python's
  `ValueError`): `digest_size` 1..64, `key` up to 64 bytes, `salt` and
  `person` up to 16 (zero-padded, as Python pads them).
  **One implementation, in `hashlib`.** The BLAKE2b and SHA-2 rows are
  `hashlib`'s (declared in `hashlib.velo`, the home-module rule), and
  `sodium.generichash(data, *, key: SecretKey | None = None, size=32)`
  and its streaming `generichash_hasher` (a `@nocopy` `GenericHasher`
  with `wipe()`) are `sodium`'s form (DEC-SODIUM-17 (b)): keyed by a
  `SecretKey`, so the key never sits in plain bytes. Its rows
  (`gh_init`, `gh_update`, `gh_digest`, `sodiumlang_hash.c`) call
  `hashliblang.h`'s C span forms with the key's SENSITIVE array; `sodium`
  no longer imports `hashlib`. libsodium's `crypto_generichash` IS
  unsalted, unpersonalised BLAKE2b, so the bytes are `hashlib.blake2b`'s
  under the same key; a bytes key is `hashlib`'s route (Python's shape).
  The default size is libsodium's 32 against Python's 64. SHA-256
  adds `crypto_hash/sha256` and the `crypto_hash` wrappers to the subset
  (4 files). SHA-1 stays pure velo (libsodium has none).
- **`secrets` (DEC-SODIUM-11).** One source of randomness, the OS's,
  through `csprng.c`. It answers only `velo_os_random_u64` today; S1 adds
  `velo_os_random_bytes(void *buf, size_t n)` beside it (`velo_lib`,
  `velo/csprng.h`, the same three OS arms), libsodium's `randombytes` is
  pointed at it (`randombytes_set_implementation` before `sodium_init`),
  and `secrets.token_bytes` (S3) reads it too, so every nonce and key
  velo makes draws through one function. `secrets` gains
  Python's `token_bytes(nbytes=32)`, `token_hex(nbytes=32)` and `compare_digest(a, b)`
  (constant time over `sodium_memcmp`; unequal lengths answer `False`).
- **`random`.** Untouched: SplitMix64, reproducible, never for keys.
- **`tls`.** Untouched: OpenSSL, optional at build time. libsodium does
  not replace it; nothing migrates.

## 7. Native lowering

**Layers.** The vendored code and `sodiumcore.c` (init once; the
randombytes hook; the misuse handler) are `velo_lib`; the rows'
functions `velo_sodiumlang_*` (`velo/lang/sodiumlang.h`) are
`velo_lang_rt` (runtime, LGPL); the VM's `nat_sodium_*` are the tool.
A program that never imports `sodium` links none of it (static archive
members); one that does gains about 335 KB.

**Rows.** `VELO_NATIVE_SODIUM_ROWS(X)` in `native_internal.h`, the zlib
table shape: `VELO_NAT_ARG_DECLARED`, each argument held to its letter
(`y` bytes, `s` str, `i` int, `U` the key's or state's `Array[U8]`,
written in place where the declaration takes it `mut`, zlib's
`array_in_place` audit), returns `BYTES`, `INT`, `BOOL`, `STR`. A
failure answer travels as zlib's does: a row that can fail answers its
bytes and writes a status into the state array or a small `mut
Array[I64]` (image's `L`), and the velo wrapper turns the status into a
`CryptoError`; S1 confirms whether written `U` needs a letter of its
own. Examples:

| Row | Letters | Answers |
|---|---|---|
| `_keygen(kind, mut k)` | `iU` | INT |
| `_public_of(kind, k)` | `iU` | BYTES |
| `_aead_encrypt(k, m, ad)` | `Uyy` | BYTES |
| `_aead_decrypt(k, c, ad, mut st)` | `UyyL` | BYTES |
| `_sign(k, m)` | `Uy` | BYTES |
| `_verify(pk, m, sig)` | `yyy` | INT |
| `_pwhash_str(pw, ops, mem)` | `yii` | STR, OFFLOAD |
| `_kdf(k, id, ctx, n, mut out)` | `UiyiU` (the wrapper `.encode()`s the context) | INT |
| `_seal_pq(m, pk)` (deferred, 5.10) | `yy` | BYTES |
| `_secretbox(k, m)` | `Uy` | BYTES |
| `hashlib._hash(alg, m, n, key, salt, person)` | `iyiyyy` | BYTES |
| `hashlib._init(alg, mut st, n, key, salt, person)` / `_update(alg, mut st, m)` / `_digest(alg, st, n)` | `iUiyyy` / `iUy` / `iUi` | INT / INT / BYTES |

**Home-module rule** (gitea #2136): the `sodium` rows bind only inside
`sodium.velo`, `hashlib`'s inside `hashlib.velo`, `secrets`' inside
`secrets.velo`; `sodium.generichash` reaches BLAKE2b through its own
rows over `hashliblang.h`'s C span forms (DEC-SODIUM-17).

**Password hashing parks** (DEC-SODIUM-9 (a)). Its rows are
`VELO_NAT_PARK_OFFLOAD` (velo/offload.h, the `fs` read rows' kind):
`prepare` copies the password and the limits into a context, `body` runs
Argon2 on a helper thread, `finish` mints the answer, `free`
`sodium_memzero`s the password copy. Where a call is not a park site the
row runs in place, as every OFFLOAD row does. These are the first
OFFLOAD rows over declared arguments (every OFFLOAD row today is an
`fs` row with `FILE_FIRST` or `STRING` arguments), so S7 teaches the
offload ops to read `VELO_NAT_ARG_DECLARED` arguments: the C-form
`cprepare` signature, the VM's prepare and the gate's park-site arm.
The helper pool (at most min(8, max(2, CPUs))) bounds how many Argon2
runs are in flight at park sites; a call that is not a park site runs
on its scheduler thread, so a login storm's peak memory is bounded by
(helpers + schedulers) x `max_memory`.

**Both backends, one C.** Parity cannot see a wrong answer both share,
so the unit tests pin outputs absolutely (known-answer vectors), the
zlib rule.

## 8. Denial of service, bounds and hardening rows

| What | Default | Knob | Profile (DEC-SODIUM-10) |
|---|---|---|---|
| `verify_password`: memory a stored hash may ask for (`needs_rehash` answers True for a hash over the caps) | 1 GiB (SENSITIVE) | `max_memory=` | hardened 256 MiB, trusted 4 GiB |
| the same: ops (`t`) | 8 | `max_ops=` | hardened 4, trusted 16 |
| the same: lanes (`p`) | 1 (libsodium's own strings) | `max_lanes=` | fixed |
| `hash_password` strength | `INTERACTIVE` | `strength=` | not moved (a profile does not change what a hash costs to check later) |
| `derive_key_from_password` | no default | required `ops=`, `memory=` | never |
| Argon2 runs in flight | the offload pool's helpers | `VELO_FILE_HELPERS` | none |
| `decrypt`, `box_open`, `seal_open`, `pull` | the input's own size (the output is smaller than the input) | none | none |

The stored-hash bound is the real one: libsodium accepts `m` up to
4 TiB, `t` up to 2^32 and `p` up to 2^24 from the string itself, so a
password database an attacker can write to is a memory and CPU bomb
without it. Argon2's allocation is the system allocator's (`mmap` or
`posix_memalign` under velo's macro table), outside a
`Domain(memory=)` budget: the caps above stand in for it. The profile
column takes effect with profile P2's knob table (until then the
`default` column is a module constant, as zlib's rows); the rows are in
`docs/hardening.md` section 1.3 (S7, S9). **The profile column is
profile P2's to wire** (DEC-SODIUM-15, 2026-12-12): docs/profile-design.md
carries a P2 row naming these caps (hardened 256 MiB / 4, trusted
4 GiB / 16); S9 does not.

## 9. Tests

- **Known answers, in C** (`tests/unit/test_sodiumlang.c`): a vector per
  row from upstream's `test/default/*.exp` and the RFCs (RFC 8032
  Ed25519, RFC 9106 Argon2id, the XChaCha20-Poly1305 draft, BLAKE2b's
  KAT), with fixed nonces through the C entry points the velo surface
  hides.
- **Upstream's own tests as the config gate** (`sodium_upstream`,
  nightly, a tool like `toml_conformance.sh`: fetched at the pinned
  SHA-256, never vendored): builds upstream's test programs for the v1
  primitives (box, box_easy, box_seal, secretbox, aead_xchacha20poly1305,
  sign, pwhash_argon2id, kdf, generichash, kx, secretstream, kem,
  kem_xwing, kem_mlkem768, hash, hash3, sodium_utils, verify1...) against the vendored, prefixed library with
  velo's macro table, on Linux, the Mac, MinGW under wine and MSVC. The
  prototype's wrong table showed this is where a bad macro shows.
- **Both backends** (`tests/lang_cases/codegen/NNN_sodium_*.velo`,
  `assert_codegen`): deterministic projections only (a signature by a
  seeded key, a kdf subkey, a raw pwhash with a fixed salt, round trips,
  lengths, every `err_*` path: a flipped bit is `err_forged`, a truncated
  stream `err_truncated`, a hostile hash string `err_too_costly`).
- **Checker pins**: a `SignPublicKey` passed to `box`, a secret key's
  `.copy()`, a bare `sodium.verify(...)` statement, reading `key._k` from
  user code: each a compile error with its message.
- **PyNaCl oracle** (`sodium_pynacl`, a system row, skip 77 without
  `nacl`; PyNaCl 1.5.0 is on super): velo boxes, seals, secretboxes,
  signs, hashes a password, opens a secretstream; Python opens, verifies, checks; and
  the reverse. `kdf` and `hashlib.blake2b` against Python's
  `hashlib.blake2b(key=, salt=, person=)` (PyNaCl has no kdf binding),
  `sha256` / `sha512` against Python's `hashlib`, `generichash` against
  PyNaCl's `crypto_generichash` (S6). X-Wing (deferred) has no oracle
  (section 5.10).
- **Sanitizers**: `tools/parity-asan.sh` and `parity-ubsan.sh` on every
  new shape; the vendored library under `build-asan` / `build-ubsan`.
- **MSVC**: the Windows box's lane ctest (the test files keep the MSVC
  rules: no `clock_gettime`, `_`-prefixed descriptor calls).
- **Placement**: born nightly behind a `nightly-sodium` row whose globs
  are `sodium.velo`, the rows, `src/velo/lib/sodium*`, and the tests; a
  regression pin of a bug fixed in a slice starts in the smoke set.

## 10. Names (R250 `sodium`, R251 `hashlib`, R252 `secrets`)

**R250, module `sodium`.** Types `CryptoError`, `SecretKey`,
`BoxSecretKey`, `BoxPublicKey`, `SignSecretKey`, `SignPublicKey`,
`KxSecretKey`, `KxPublicKey`, `XWingSecretKey`, `XWingPublicKey`,
`KdfKey`, `Session` (`rx`, `tx`), `Encryptor`, `Decryptor`,
`GenericHasher` (R254), `Strength`
(`INTERACTIVE`, `MODERATE`, `SENSITIVE`). Static methods `generate`,
`from_bytes`, `from_seed`; methods `secret_bytes`, `to_bytes`, `wipe`,
`header`, `push`, `pull`, `finish`; property `public_key`. Tasks
`encrypt`, `decrypt`, `secretbox`, `secretbox_open`, `box`, `box_open`,
`seal`, `seal_open`, `seal_pq`, `seal_pq_open`, `sign`, `sign_combined`,
`verify`, `open_signed`, `hash_password`, `verify_password`,
`needs_rehash`, `derive_key_from_password`, `derive_key`, `derive_bytes`,
`client_session`, `server_session`, `encryptor`, `decryptor`,
`generichash`, `generichash_hasher` (R254). Keywords `ad`, `to`, `sender`, `final`, `strength`,
`max_memory`, `max_ops`, `max_lanes`, `ops`, `memory`, `key`, `size`,
`rekey` (S8).
Constants `err_*` (5.1). **R251, `hashlib`:** `blake2b`, `sha256`,
`sha512`, `blake2b_hex`, `sha256_hex`, `sha512_hex`, `Hasher`
(`update`, `digest`, `hexdigest`), `blake2b_hasher`, `sha256_hasher`,
`sha512_hasher`, keywords `digest_size`, `key`, `salt`, `person`.
**R252, `secrets`:** `token_bytes`, `token_hex`, `compare_digest`
(Python's). Checked against naming.md: R3 (snake_case, Python's
borrowed spellings kept), R4 (enum members), R5 (`public_key` a noun
property), R6 (one-word keywords; `max_memory`, `max_ops` follow
`max_output`). `box`/`seal`/`open`/`secretbox`/`generichash`/`needs_rehash`
are libsodium's and PyNaCl's words (`needs_rehash` a borrowed predicate,
so R5's `is_` does not apply); `sign_combined`, `open_signed` and
`seal_pq` are velo's (section 5.10; `XWing*Key`, `seal_pq` and
`seal_pq_open` stay reserved for 0.1.6, DEC-SODIUM-14, and ship in no v1
slice). A
slice that finds a name wrong amends its row before landing.

## 11. Slices

| Slice | What | Needs |
|---|---|---|
| S0 | this document, the rulings, R250..R252 | |
| S1 | `src/velo/lib/sodium/` (the 95-file subset, `LICENSE`, `VENDOR.txt`, the subset script), the per-platform macro table and flags in CMake, `velo_sodium_prefix.h` and its generator, `sodiumcore.c`, `velo_os_random_bytes` in `csprng.c`, gates `sodium_symbols` and `sodium_upstream`, `docs/vendor.md`, `LICENSES/ISC.txt`; built and upstream-tested on Linux, Mac, MinGW, MSVC; no velo surface | S0 |
| S2 | sensitive arrays: the mark, the arena's span list zeroed on release / reset / rewind, the VM's free, deep copy (DEC-SODIUM-5 (a)); a runtime slice with its own unit tests; `sodium.velo` with `CryptoError` and `SecretKey`'s storage (`generate`, `from_bytes`, `secret_bytes`, `wipe`), the first consumer and what parity runs | S0 (parallel to S1) |
| S3 | `sodium`: `encrypt`/`decrypt`, `secretbox`/`secretbox_open`, the sign types and four tasks; `secrets.token_bytes`/`token_hex`/`compare_digest`; the user doc `docs/lang/sodium.md`; the oracle row | S1, S2 |
| S4 | box, sealed box, kx | S3 |
| S5 | DEFERRED to 0.1.6 (DEC-SODIUM-14, gitea #2198): the X-Wing sealed box (`XWing*Key`, `seal_pq`, `seal_pq_open`) | S4 |
| S6 | LANDED: `hashlib`: `blake2b`, `sha256`, `sha512`, `Hasher`; `sodium.generichash` over `hashlib.blake2b` | S1, S3 |
| S6b | LANDED: DEC-SODIUM-17: `Hasher.wipe()`; `generichash` keyed by a `SecretKey`, `generichash_hasher` / `GenericHasher` | S6, S8 |
| S7 | pwhash (the first OFFLOAD rows over declared arguments: the offload ops learn them; the stored-hash caps), kdf; hardening rows | S3 |
| S8 | LANDED: secretstream (`Encryptor`, `Decryptor`, move-only state, section 4.1) | S3 |
| S9 | LANDED: the DoS census rows, the hardening rows, a bench (`bench/sodium/`: X25519 without asm, Argon2, AEAD throughput vs PyNaCl; numbers pending an idle box), the user doc's last pass; the profile column is P2's (DEC-SODIUM-15) | S4..S8 |

## 12. Decisions (DEC-SODIUM-*), RULED by the user 2026-12-11 and 2026-12-12

DEC-SODIUM-1..5 and 7..11 were ruled (a), the recommendation;
DEC-SODIUM-6 (b), DEC-SODIUM-12 (c) and DEC-SODIUM-13 (b). Each entry
keeps its options as they were put, with the ruling after them.

- **DEC-SODIUM-1, the provider.** (a) libsodium 1.0.22 vendored as the
  v1 subset (79 files then, 95 with section 5.10's X-Wing and SHA-2; no asm), prefixed, built by our CMake on all
  four toolchains: one set of bytes everywhere, always present, about
  280 KB (now 335 KB) per program that uses it, an upgrade re-derives the subset.
  (b) The whole `src/libsodium` tree vendored, only the subset compiled:
  simpler upgrades, 50k lines in the tree. (c) The system's libsodium,
  vendored on Windows only: two configurations, Debian's 1.0.18 lacks
  1.0.20-stable's `crypto_core_ed25519_is_valid_point` fix. Recommended (a). **RULED (a)**.
- **DEC-SODIUM-2, the home.** (a) One module `sodium`, named for the
  library and its formats, the `zlib` precedent. (b) A provider-neutral
  package `crypto` (`crypto.box`, `crypto.sign`...): reads well, but
  claims a name every future crypto module would want. (c) PyNaCl's
  `nacl`. Recommended (a). **RULED (a)**.
- **DEC-SODIUM-3, key types.** (a) A type per key kind and per half:
  `SecretKey`, `Box{Secret,Public}Key`, `Sign{Secret,Public}Key`,
  `Kx{Secret,Public}Key`, `KdfKey` (box and kx kept apart). (b) PyNaCl's
  names (`PrivateKey`, `PublicKey`, `SigningKey`, `VerifyKey`): familiar,
  but `PrivateKey` names no purpose and would need a twin for kx. (c)
  One `Key` with a run-time kind: a misuse found at run time instead of
  by the checker. Recommended (a). **RULED (a)**.
- **DEC-SODIUM-4, construction.** (a) `@staticmethod`s on each type
  (`SignSecretKey.generate()`, `.from_bytes(b)`): the first stdlib use
  of `@staticmethod`, PyNaCl's and Rust's shape. (b) Module tasks
  (`sodium.sign_key()`, `sodium.sign_key_from_bytes(b)`): the zlib/image
  shape, fourteen names. Recommended (a). **RULED (a)**.
- **DEC-SODIUM-5, wiping secrets.** (a) Explicit `wipe()` plus a runtime
  prerequisite (S2): a SENSITIVE mark on arrays that the arena zeroes at
  release, reset and rewind and the VM zeroes at free, both backends:
  "wiped when dropped" holds. (b) Explicit `wipe()` only, documented as
  best effort (PyNaCl and Go wipe nothing): no runtime change. (c) Keys
  in libsodium's guarded heap (`sodium_malloc`: guard pages, `mlock`) as a
  new builtin resource kind closed at the owning task's end: strongest,
  but a new per-task registration in the cancel and finaliser sets, a
  checker type, `RLIMIT_MEMLOCK`, and 3-4 pages per key. Recommended (a). **RULED (a)**.
- **DEC-SODIUM-6, secret-key encryption.** (a) One primitive,
  XChaCha20-Poly1305 AEAD (`encrypt`/`decrypt`, optional `ad`);
  NaCl's `secretbox` (XSalsa20-Poly1305) not in v1. (b) Both, `secretbox`
  for interop with PyNaCl's `SecretBox` and Go's `nacl/secretbox`. (c)
  `secretbox` as the default (NaCl tradition, no `ad`). Recommended (a);
  (b)'s interop can be a later row. (`box` keeps XSalsa20 inside: that is
  what PyNaCl and Go read.) **RULED (b)**: both, `secretbox` for interop (section 5.3).
- **DEC-SODIUM-7, nonces.** (a) No nonce parameter on any public call;
  fixed-nonce vectors are tested in C only. (b) (a) plus loud
  explicit-nonce variants (`encrypt_with_nonce(key, nonce: Nonce, ...)`)
  for protocols that dictate one. (c) An optional `nonce=` keyword
  (PyNaCl): the reuse foot-gun on the main path. Recommended (a), (b)
  when a protocol needs it. **RULED (a)**.
- **DEC-SODIUM-8, failures.** (a) One `error struct CryptoError(msg,
  code)` with `err_*` codes, every check `T ! CryptoError` (`verify` is
  `None ! CryptoError`, which cannot be dropped unseen). (b) A sum of
  error structs per family (`Forged | BadSignature | BadKey`). (c)
  `verify` answers `bool`: silently droppable. Recommended (a). **RULED (a)**.
- **DEC-SODIUM-9, where Argon2 runs.** (a) On the offload pool, the
  task parked (36 ms to 1 s of CPU otherwise stalls a whole scheduler);
  the pool also caps concurrent runs. (b) Inline (simple, stalls every
  task on that scheduler). Recommended (a). **RULED (a)**.
- **DEC-SODIUM-10, password-hash bounds and the profile.** (a)
  `verify_password` / `needs_rehash` parse a stored hash and refuse one
  over `max_memory` (1 GiB) / `max_ops` (8) / `max_lanes` (1) with
  `err_too_costly`; the profile moves the two caps (hardened 256 MiB /
  4, trusted 4 GiB / 16); `hash_password`'s strength stays `INTERACTIVE`
  under every profile; `derive_key_from_password` has no defaults. (b)
  As (a), but the profile also moves `hash_password`'s strength
  (hardened `MODERATE`). (c) No caps (libsodium's own: 4 TiB). Recommended (a). **RULED (a)**.
  S7 reads "refuse" as `verify_password`'s alone: `needs_rehash` answers
  True (rehash) for a malformed or over-cap stored hash (5.6).
  **CONFIRMED by the user 2026-12-12**: the refusal (`err_too_costly`) is
  `verify_password`'s alone.
- **DEC-SODIUM-11, randomness.** (a) The OS through `csprng.c` is the
  one source; libsodium's `randombytes` is pointed at it; `secrets`
  gains `token_bytes`, `token_hex`, `compare_digest`. (b) libsodium's
  `randombytes` becomes the source and `secrets` moves onto it. (c) Two
  sources side by side. Recommended (a). **RULED (a)**.
- **DEC-SODIUM-12, hashing.** (a) BLAKE2b, SHA-256 and SHA-512 go to
  `hashlib` under Python's names (`blake2b(key=, salt=, person=,
  digest_size=64)`, `sha256`, `sha512`, a streaming `Hasher`); `sodium`
  has none. (b) `sodium.generichash` only (libsodium's name, 32-byte
  default). (c) Both. Recommended (a). **RULED (c)**: both, one implementation: the rows are `hashlib`'s and `sodium.generichash` is the thin form over `hashlib.blake2b` (section 6).
- **DEC-SODIUM-13, v1 scope.** (a) Section 5 as listed; out: X-Wing /
  ML-KEM-768 (new in 1.0.22, no PyNaCl oracle yet), AES-256-GCM and
  AEGIS (hardware-dependent availability), HMAC, ristretto255, raw
  scalar multiplication, secretbox, Ed25519-to-X25519 conversion. (b)
  (a) plus X-Wing `seal` as a post-quantum option now. (c) A smaller v1:
  AEAD, sign, pwhash only. Recommended (a). **RULED (b)**: (a) plus the X-Wing sealed box, its own slice S5 after
  S4 (section 5.10); `secretbox` is in, per DEC-SODIUM-6 (b).

- **DEC-SODIUM-14, the X-Wing sealed box (S5).** RULED by the user
  2026-12-12: DEFERRED to 0.1.6 as gitea #2198. `seal_pq` would be a
  velo-own format with no oracle; wait for HPKE with X-Wing and take its
  format then. The X-Wing code stays in the vendored subset; sections
  5.10, 11 and 13 and docs/lang/sodium.md promise nothing of it in v1.
- **DEC-SODIUM-15, S9's profile column.** RULED by the user 2026-12-12:
  the profile column of section 8 (the stored-hash caps, hardened
  256 MiB / 4, trusted 4 GiB / 16, per DEC-SODIUM-10 (a)) moves to
  profile P2 (gitea #2030, docs/profile-design.md, which carries the row);
  S9 does the rest (the DoS census rows, the bench, the user doc's last
  pass).
- **DEC-SODIUM-16, a stream's state on copy.** S8's first design (the
  state records its own address, zlib's guard) was unsound under address
  reuse and diverged on result copies (section 4.1). Options: (a) MOVE
  ON COPY, a runtime move-only array mark both array copies honour; (b) a
  checker rule refusing every crossing of a stream; (c) the C gate
  declining result copies. RULED (a) by the user 2026-12-12 ("as
  recommended"); section 4.1 is the contract.
- **DEC-SODIUM-17, wiping a Hasher and keying generichash.** RULED by the
  user 2026-12-12, a small slice after S8, before S9: (a)
  `Hasher.wipe()` with `SecretKey.wipe`'s semantics (zero now, any later
  use FAULTS, twice is harmless); (b) a keyed `sodium.generichash` (and
  its streaming form) takes a `SecretKey`, so the key never sits in plain
  bytes; `hashlib` keeps bytes keys (Python's shape, no dependency on
  `sodium`); the user doc points careful users at the `SecretKey` form.
  Shape RULED (a) 2026-12-12: `generichash(data, *, key: SecretKey |
  None = None, size=32)` and `generichash_hasher(*, key=None, size=32)
  -> GenericHasher` (R254); bytes keys leave `sodium`. Why: one way per
  module, and a `sodium` key never sits in plain bytes. A `bytes |
  SecretKey` parameter does not parse today (no inline unions or scalar
  sum variants, gitea #2176, 0.1.6), but this shape stands once #2176 is
  fixed. `Hasher.wipe()` and `GenericHasher.wipe()` zero the state now
  (rows `hashlib._wipe`, `sodium._wipe`); a later use FAULTS "hasher was
  wiped".

## 13. Prototype (2026-12-11, outside the tree)

In `/var/tmp/velo-scratch/sodium1/` (not kept):

- Downloaded `libsodium-1.0.22.tar.gz` (2,008,529 bytes, SHA-256
  `adbdd8f1...3349`) and its `.minisig`; the signature verifies against
  libsodium's published key `RWQf6LRCGA9i53mlYecO4IzT51TGPpvWucNSCh1CBM0QTaLn73Y7GFO3`
  (checked with PyNaCl: BLAKE2b-512 prehash, Ed25519, and the trusted
  comment's global signature).
- configure + make, full and `--enable-minimal`: archive text 555 KB vs
  512 KB; a program using all of v1 linked the same text size from
  either (338,867 B, of which libsodium 269,687 B: ed25519 tables
  65 KB, AEGIS soft 31 KB, sandy2x 10.5 KB...). `sodium_init` alone pulls
  every dispatched variant (284 KB for an empty program).
- The v1 closure from the link map, without the two `.S` files, plus
  the C Salsa20 and the XChaCha20 box/secretbox/stream and generichash
  files upstream's tests need: 79 `.c` files, 18,082 lines; built with
  one gcc invocation per file and build.zig's Linux macros, no
  autoconf; 525 global symbols; the v1 program 280,950 B of text, runs.
- Upstream's tests against it, Linux gcc: box, box2, box_easy,
  box_easy2, box_seal, secretbox, secretbox_easy, aead_xchacha20poly1305,
  sign, pwhash_argon2id, kdf, generichash, generichash2, generichash3,
  kx, secretstream_xchacha20poly1305, sodium_utils, verify1: 18 of 18
  pass. Without `HAVE_SYSCONF` / `HAVE_*` OS rows, 13 aborted in
  `_sodium_malloc`'s assertion.
- MinGW-w64 cross build of the same 79 files (Windows macro table,
  `SODIUM_STATIC`), upstream's box_easy, box_seal,
  aead_xchacha20poly1305, sign, pwhash_argon2id, kdf, generichash, kx,
  secretstream_xchacha20poly1305, sodium_utils under wine: 10 of 10
  pass. MSVC and the Mac (arm64, `HAVE_ARMCRYPTO`) are S1's to prove.
- Argon2id through PyNaCl on super (load about 3): INTERACTIVE 36 ms,
  MODERATE 199 ms.
- After the rulings, X-Wing and SHA-2 added: `crypto_kem`, `kem_xwing`,
  `kem_mlkem768` (+ ref), `hash_sha3`, `keccak1600` (ref and the arm64
  SHA3 variant), SHAKE128/256 (+ ref), `crypto_hash`, `hash_sha256` (+
  cp), `hash_sha512`: 95 `.c` files, 20,894 lines, 620 global symbols.
  Upstream's kem, kem_xwing, kem_mlkem768, hash_sha3256, hash_sha3512,
  hash and hash3 pass; X-Wing keygen / encapsulate / decapsulate round
  trips (public key 1216 B, secret key 32 B, ciphertext 1120 B); the v1
  program with X-Wing is 334,931 B of text (+54 KB). The file list is
  kept beside the prototype (`v1-subset-files.txt`) for S1.
  (X-Wing's sealed box was then deferred to 0.1.6, DEC-SODIUM-14; the
  X-Wing code stays in the subset, so the sizes above still hold.)

**S1, in the tree (2026-12-11).** The list grew by the three arm64
sources an x86 link never needs (`aegis128l_armcrypto.c`,
`aegis256_armcrypto.c`, `argon2-fill-block-neon.c`: `HAVE_ARMCRYPTO` makes
the dispatch name them): 98 `.c` (21,252 lines) and the 134 headers they
reach (15,492 lines; the ed25519 tables are most of it), derived by
`tools/sodium_vendor.py`, whose `check` (the set is the release's closure)
`sodium_upstream` runs after its own byte check. The macro table is a header, `velo_sodium_config.h` (one copy for
the build, sodiumcore.c and upstream's tests), not CMake definitions. The
prefix header renames 658 names, the union of the Linux x86-64 and macOS
arm64 builds. Upstream's test programs that link against the subset
alone are 60 of 81; all 60 pass with gcc and clang on Linux, under wine
(MinGW), with MSVC and with Apple clang on arm64. Teeth: the table without
`HAVE_SYSCONF` fails 50 of them (sodium_malloc aborts). A velo binary
that calls nothing gains nothing (the members are not linked).
