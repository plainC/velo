<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The `sodium` module: cryptography that is hard to misuse

`sodium` (gitea #2171, [docs/sodium-design.md](../sodium-design.md))
encrypts, authenticates, signs, agrees on keys, hashes passwords and
data, and derives keys over libsodium 1.0.22,
vendored into the runtime (`src/velo/lib/sodium/`, every symbol renamed
`velo_sodium_*`) and reached through builtin-registry `@native` rows, so
both backends run the same C and produce the same bytes on Linux, macOS
and Windows. The module is RUNTIME code an app links; an app that never
imports it carries none of libsodium.

The API makes the easy call the safe one:

- **No nonce parameter anywhere.** Every nonce is 24 fresh random bytes
  from the operating system, chosen inside the call and written in front
  of the output. A nonce cannot be reused by accident because no caller
  ever holds one.
- **A type per key kind.** A `SecretKey` encrypts, a `SignSecretKey`
  signs, a `SignPublicKey` verifies, a `BoxPublicKey` is written to, a
  `KxSecretKey` agrees on session keys; passing one where another belongs
  is a compile error, not a run-time surprise.
- **Every check is `T ! CryptoError`.** A failed decryption or signature
  cannot be ignored: `sodium.verify(pk, msg, sig)` as a bare statement
  does not compile, so the caller writes `!`, a `match`, or a deliberate
  `_ =`.
- **Secret keys do not leak by accident.** They are `@nocopy`, print as
  `SecretKey(<secret>)`, compare by identity only (`==` never reads their
  bytes, so no timing comparison of secrets), and their bytes are wiped when the
  memory holding them is given back (below).

```velo
import sodium

task main() -> None ! sodium.CryptoError:
    """Encrypt, decrypt, sign, verify."""
    key = sodium.SecretKey.generate()
    ct = sodium.encrypt(key, b"attack at dawn", ad=b"msg-7")
    print(sodium.decrypt(key, ct, ad=b"msg-7")!)
    signer = sodium.SignSecretKey.generate()
    sig = sodium.sign(signer, b"release 1.2")
    sodium.verify(signer.public_key, b"release 1.2", sig)!
    print("verified")
```

prints `b"attack at dawn"`, then `verified`.

## Errors

Every failure is one error struct, `sodium.CryptoError(msg, code)`, with
`code` one of the module's constants:

| Constant | Meaning |
|---|---|
| `err_forged` | authentication failed: a wrong key, a wrong `ad`, or tampering. Which one is never said. |
| `err_bad_signature` | a signature did not verify |
| `err_key_length` | an imported key, seed or public key has the wrong size |
| `err_bad_key` | an imported box or kx public key is of small order or not canonically encoded |
| `err_too_short` | a ciphertext or signed message is shorter than its overhead |
| `err_password` | `verify_password`: the password does not match |
| `err_bad_hash` | a stored password hash is malformed, or not Argon2id |
| `err_too_costly` | a stored password hash asks for more memory or time than allowed |

(`err_truncated` is reserved for the streams to come.)

Data from outside is an error; a program's own mistake is a fault: using a
key after `wipe()` faults with `sodium: key was wiped`.

## Keys

| Type | Made by | Used by |
|---|---|---|
| `SecretKey` (32 bytes) | `generate()`, `from_bytes(b)` | `encrypt`, `decrypt`, `secretbox`, `secretbox_open` |
| `SignSecretKey` (the 32-byte Ed25519 seed) | `generate()`, `from_seed(seed)`, `from_bytes(b)` | `sign`, `sign_combined`; `.public_key` |
| `SignPublicKey` (32 bytes) | `.public_key`, `from_bytes(b)` | `verify`, `open_signed` |
| `BoxSecretKey` (32 bytes, X25519) | `generate()`, `from_seed(seed)`, `from_bytes(b)` | `box` (as `sender`), `box_open`, `seal_open` (as `to`); `.public_key` |
| `BoxPublicKey` (32 bytes) | `.public_key`, `from_bytes(b)` | `box` (as `to`), `box_open` (as `sender`), `seal` |
| `KxSecretKey` (32 bytes, X25519) | `generate()`, `from_seed(seed)`, `from_bytes(b)` | `client_session`, `server_session`; `.public_key` |
| `KxPublicKey` (32 bytes) | `.public_key`, `from_bytes(b)` | the other side of `client_session`, `server_session` |
| `KdfKey` (32 bytes) | `generate()`, `from_bytes(b)` | `derive_key`, `derive_bytes` |

`from_bytes` / `from_seed` answer `T ! CryptoError` (`err_key_length`
for the wrong size; for `BoxPublicKey` and `KxPublicKey`, `err_bad_key`
for a point of small order, whose shared secret would not depend on the
other side's key, and for a second encoding of a point (bit 255 set, or u
at least 2^255 - 19), which would give one key two names that compare
unequal; a key that imports can always be used). Box and kx
keys are both X25519 but are kept apart: one key, one protocol. A box key's
`from_seed` derives the key PyNaCl's `PrivateKey.from_seed` does; a kx
key's, libsodium's `crypto_kx_seed_keypair`'s. The secret types have
`secret_bytes()`, the one way out, for storing a key: it answers an
ordinary `bytes` that the program then owns and that nothing wipes. A signing key's bytes are its seed,
RFC 8032's private key and what PyNaCl's `SigningKey.encode()` and Go's
`ed25519.PrivateKey.Seed()` hold, so `from_seed` and `from_bytes` are the
same door; the same seed is the same key every time.

A public key is not secret: `to_bytes()` answers its bytes, `str()`
shows `SignPublicKey(9f2c...e1)` (or `BoxPublicKey(...)`,
`KxPublicKey(...)`), and `==` and `hash()` compare its bytes, so a public
key can key a dict of peers.

### Wiping

A secret key's bytes live in memory the runtime marks sensitive. When
that memory is given back (the loop pass that made the key ends and its
memory is reused, or the task that holds the key ends) the runtime zeroes
it first, on both backends. That is not the moment the key is dropped: a
loop pass that parks (awaits, receives from a channel, pulls a generator)
keeps its keys until the task ends. A program that must erase a key at a
known point calls `key.wipe()`, often from a `defer:` block; any later use
of that key, or of an alias of it (another name, a struct field, a list
element), faults.

A key passed to `spawn` or to a generator, or sent on a channel, is
copied: the copy is a second key, sensitive and wiped by the same rule,
but `wipe()` on the original does not reach it. A task that receives a key
it must erase promptly wipes its own copy.

What is not wiped: the `bytes` that `secret_bytes()` answers, a decrypted
plaintext, a password `str`. Nothing here stops the operating system from
swapping memory to disk (no `mlock`), and a core dump holds what memory
holds.

## Secret-key encryption

| Task | Answers |
|---|---|
| `encrypt(key, msg, *, ad=b"")` | nonce (24) + ciphertext + tag (16): XChaCha20-Poly1305, 40 bytes longer than `msg` |
| `decrypt(key, ct, *, ad=b"")` | `bytes ! CryptoError`: the message, or `err_too_short` (under 40 bytes) / `err_forged` |
| `secretbox(key, msg)` | nonce (24) + MAC (16) + ciphertext: NaCl's secretbox (XSalsa20-Poly1305) |
| `secretbox_open(key, ct)` | `bytes ! CryptoError`, as `decrypt` |

`ad`, associated data, is authenticated but not encrypted: a record id, a
header, anything the ciphertext must not be moved away from. `decrypt`
needs the same `ad` the ciphertext was sealed with.

Use `encrypt`. `secretbox` exists to talk to NaCl programs: its output is
exactly what PyNaCl's `SecretBox(key).encrypt(msg)` makes and opens, and
what Go's `nacl/secretbox` opens once the caller splits the first 24
bytes off as the nonce. It takes no `ad`. The same `SecretKey` serves
both, but a ciphertext of one does not open as the other.

## Signatures

| Task | Answers |
|---|---|
| `sign(key, msg)` | the 64-byte Ed25519 signature |
| `verify(key, msg, sig)` | `None ! CryptoError`: `err_bad_signature` when `sig` is not the key's signature of `msg` |
| `sign_combined(key, msg)` | signature (64) + `msg`, libsodium's and PyNaCl's signed-message form |
| `open_signed(key, signed)` | `bytes ! CryptoError`: the message, once its signature verifies; `err_too_short` under 64 bytes |

Ed25519 signatures are deterministic: one key signs one message to the
same 64 bytes every time.

## Public-key encryption

| Task | Answers |
|---|---|
| `box(msg, *, to, sender)` | nonce (24) + MAC (16) + ciphertext: NaCl's box (X25519, XSalsa20-Poly1305), 40 bytes longer than `msg` |
| `box_open(ct, *, sender, to)` | `bytes ! CryptoError`: the message, or `err_too_short` (under 40 bytes) / `err_forged` |
| `seal(msg, *, to)` | ephemeral public key (32) + MAC (16) + ciphertext: NaCl's sealed box, 48 bytes longer than `msg` |
| `seal_open(ct, *, to)` | `bytes ! CryptoError`, as `box_open` (`err_too_short` under 48 bytes) |

```velo
alice = sodium.BoxSecretKey.generate()
bob = sodium.BoxSecretKey.generate()
ct = sodium.box(b"hi", to=bob.public_key, sender=alice)
print(sodium.box_open(ct, sender=alice.public_key, to=bob)!)
anon = sodium.seal(b"hi", to=bob.public_key)
print(sodium.seal_open(anon, to=bob)!)
```

The keys are keyword-only: a swap of the two roles is a compile error, not
a ciphertext nobody can open. A box proves who sent it: it opens only
under `to`'s secret key and `sender`'s public key. The pair shares one
key, so the sender can open its own box again (`box_open(ct,
sender=bob.public_key, to=alice)`), and so can the recipient write one
that looks like the sender's: a box authenticates the pair, not the
direction. Sign as well when a third party must be convinced who wrote a
message. A sealed box says nothing about its sender: its key is made for
the one message and forgotten.

## Key exchange

| Task | Answers |
|---|---|
| `client_session(key, server)` | a `Session`: libsodium's `crypto_kx` client keys with the server's `KxPublicKey` |
| `server_session(key, client)` | the server's `Session` with the client's `KxPublicKey` |

```velo
c = sodium.KxSecretKey.generate()
s = sodium.KxSecretKey.generate()
mine = sodium.client_session(c, s.public_key)
theirs = sodium.server_session(s, c.public_key)
ct = sodium.encrypt(mine.tx, b"hello server")
print(sodium.decrypt(theirs.rx, ct)!)
```

A `Session` (`@nocopy`) holds two `SecretKey`s: `rx` opens what the other
side sends, `tx` seals what this side sends; the client's `tx` is the
server's `rx`. They go straight into `encrypt` and `decrypt` and are wiped
like any `SecretKey`.

## Passwords

| Task | Answers |
|---|---|
| `hash_password(password, *, strength=Strength.INTERACTIVE)` | the Argon2id hash to store: `$argon2id$v=19$m=65536,t=2,p=1$<salt>$<hash>` |
| `verify_password(stored, password, *, max_memory=1 GiB, max_ops=8, max_lanes=1)` | `None ! CryptoError`: `err_password`, `err_bad_hash` or `err_too_costly` |
| `needs_rehash(stored, *, strength=Strength.INTERACTIVE)` | whether `stored` was made at another strength (or is not an Argon2id hash) |
| `derive_key_from_password(password, salt, *, ops, memory)` | the `SecretKey` Argon2id derives from the password and a 16-byte salt |

```velo
stored = sodium.hash_password("correct horse")    # keep this string
sodium.verify_password(stored, attempt)!          # at the next login
if sodium.needs_rehash(stored):
    stored = sodium.hash_password(attempt)        # once it verified
```

A stored hash carries its own random salt and its cost, so
`verify_password` needs nothing else, and two hashes of one password
differ. `Strength` is libsodium's three presets: `INTERACTIVE` (64 MiB, 2
passes, about 36 ms), `MODERATE` (256 MiB, 3) and `SENSITIVE` (1 GiB, 4);
a higher one costs the same again at every login. `needs_rehash(stored,
strength=s)` says when a stored hash was made at another cost, so a
program that raises its strength rehashes each password at the next
successful login.

**A stored hash is input.** Its cost is whatever the string says, and
libsodium alone would run a string asking for 4 TiB and 2^32 passes, so a
password table an attacker can write to would be a memory and CPU bomb.
`verify_password` reads the cost first and fails `err_too_costly`, before
Argon2 runs, for one over `max_memory` bytes, `max_ops` passes or
`max_lanes` lanes (1 GiB, 8 and 1 by default: `SENSITIVE` fits). A string
over 127 bytes, holding a NUL, or not Argon2id v19 fails `err_bad_hash`.
Hashes made elsewhere verify when they are Argon2id with lanes within the
limit: PyNaCl's `argon2id.str` and libsodium's `crypto_pwhash_str`.

`derive_key_from_password` is Argon2id's raw form (PyNaCl's
`argon2id.kdf(32, password, salt, opslimit=ops, memlimit=memory)`): the
same password, salt and cost give the same key, so it can reopen what it
encrypted. It has no defaults, on purpose: a default that moved would
change every key derived with it. The salt is random
(`secrets.token_bytes(16)`) and stored beside what the key protects. A
salt of another size, `ops` outside 1..2^32-1 or `memory` outside 8 KiB..4
TiB faults: they are the program's own constants.

**Argon2 runs off the scheduler.** It takes tens of milliseconds to
seconds of one core and its memory, which would stall every task on that
scheduler thread. Where the call is a park site, `hash_password`,
`verify_password` and `derive_key_from_password` run it on the offload
pool's helper threads (`VELO_FILE_HELPERS`, at most min(8, max(2, CPUs)))
with the calling task parked, on both backends; at most that many run at
once there. Calls that are not park sites run on their scheduler threads,
so a login storm's memory is bounded by (helpers + schedulers) times
`max_memory`. Keep that product under the process's memory limit: Argon2
maps its memory and touches every page, so under a container or cgroup
limit an over-large cost is the process killed, not a fault. The pool's
queue has no limit and is shared with `fs`'s offloaded calls. A
call is a park site when it stands alone in its statement (`h =
sodium.hash_password(pw)`, `sodium.verify_password(h, pw)!`, a `match`
on it) inside a task that may park (one the program spawns, `main`, or
one whose every call is itself such a statement), in a program that
spawns tasks at all. **One call of any of them in an expression
elsewhere (`print(sodium.hash_password(pw))`, an argument, a `return`)
makes every call of that task in the program run in place**, on its
scheduler thread (gitea #2190); the answer is the same either way. A
task cancelled while parked on Argon2 drops the call: a job not yet
started does no work, one already running finishes on its helper; either
way the helper then frees and wipes the password copy and the key.
Argon2's own working memory is unmapped on POSIX but, on Windows, freed
to the heap without being cleared (libsodium's behaviour).

## Key derivation

| Task | Answers |
|---|---|
| `derive_key(key, subkey_id, context)` | the `KdfKey`'s subkey number `subkey_id` (0 or more) as a `SecretKey` |
| `derive_bytes(key, subkey_id, context, size)` | the same derivation as `size` (16..64) ordinary bytes |

```velo
master = sodium.KdfKey.generate()
k1 = sodium.derive_key(master, 1, "messages")
k2 = sodium.derive_key(master, 2, "messages")
```

libsodium's `crypto_kdf_derive_from_key`: one master key, any number of
independent subkeys. `context` is exactly 8 bytes naming what the keys are
for (another size faults: it is a program constant); two contexts never
give the same key. `derive_bytes` is for a key another library takes; the
program owns those bytes (and the working array they are made in) and
nothing wipes them.

## Streams

`secretstream` encrypts data too large for one `encrypt`, a chunk at a
time, so that a chunk cut off, dropped, repeated or moved is detected
(libsodium's `crypto_secretstream_xchacha20poly1305`):

```velo
mut enc = sodium.encryptor(key)                # a fresh random header
out.write(enc.header())                        # 24 bytes, first
for chunk in chunks:
    out.write(enc.push(chunk))                 # 17 bytes longer each
out.write(enc.push(last, final=True))

mut dec = sodium.decryptor(key, header)!       # Decryptor ! CryptoError
pt = dec.pull(c)!                              # bytes ! CryptoError
dec.finish()!                                  # err_truncated before the final chunk
```

A chunk carries no length of its own: write each with its length (or
read fixed-size chunks) so the reader can split them again. `push` takes
`ad=` (authenticated, not encrypted; `pull` needs the same) and
`rekey=True` (the stream's key changes after that chunk, so a later
compromise does not open what came before). `pull` fails
`err_too_short` for a chunk under 17 bytes and `err_forged` for a wrong
key or `ad`, a chunk out of order, from another stream, tampered with, or
any chunk after the final one; a failed chunk does not move the stream.
Always call `finish()`: a stream cut short at a chunk boundary opens
every chunk it has, and only `finish()` says the end never came.

An `Encryptor` or `Decryptor` holds the stream's key: it prints as
`Encryptor(<secret>)`, is zeroed when its memory is given back, and lives
in one place (two copies would encrypt under the same nonces). `.copy()`
does not compile; any other copy (a `.deepcopy()`, a spawn argument or
result, a channel send, a `parallel for` body's capture, even one that
only reads `header()`) TAKES the stream over, and the value it was made
from FAULTS at its next use. So a stream can be made in one task and
used in another, but never in two. A `push` after `final=True` FAULTS
too, and `rekey=True` beside `final=True` does nothing (nothing follows a
final chunk).

## Hashing

BLAKE2b, SHA-256 and SHA-512 live in `hashlib`, under Python's names, over
the same libsodium; `sodium.generichash` is libsodium's form, keyed by a
`SecretKey` so the key never sits in plain bytes (a bytes key is
`hashlib.blake2b`'s, the same digest; prefer the `SecretKey` form for a
MAC key you guard):

```velo
import hashlib
import sodium

d = hashlib.sha256(b"abc")                          # 32 bytes
h = hashlib.blake2b_hex(data, digest_size=32)       # Python's hexdigest()
mac = hashlib.blake2b(msg, key=mac_key)             # a keyed hash: a MAC
g = sodium.generichash(msg, key=sk, size=32)        # sk: a SecretKey
mut gh = sodium.generichash_hasher(key=sk)          # streaming, wipe()able
mut s = hashlib.sha512_hasher()                     # streaming
s.update(part1)
s.update(part2)
print(s.hexdigest())
```

| Task | Answers |
|---|---|
| `hashlib.blake2b(data, *, digest_size=64, key=b"", salt=b"", person=b"")` | BLAKE2b, `digest_size` 1..64 bytes, keyed by `key` (up to 64 bytes), `salt` and `person` up to 16 bytes each |
| `hashlib.sha256(data)`, `hashlib.sha512(data)` | SHA-256 (32 bytes), SHA-512 (64) |
| `blake2b_hex`, `sha256_hex`, `sha512_hex` | the same, as lowercase hex |
| `hashlib.blake2b_hasher(...)`, `sha256_hasher()`, `sha512_hasher()` | a streaming `Hasher`: `update(data)`, `digest()`, `hexdigest()` |
| `sodium.generichash(data, *, key=None, size=32)` | BLAKE2b keyed by a `SecretKey` (or none), `size` 1..64, libsodium's 32 by default: the bytes of `hashlib.blake2b(data, digest_size=size, key=<its bytes>)` |
| `sodium.generichash_hasher(*, key=None, size=32)` | a streaming `GenericHasher`: `update`, `digest`, `hexdigest`, `wipe` |

A parameter out of range (a `digest_size` of 0 or 65, a 65-byte key, a
17-byte salt) FAULTS, as Python raises `ValueError`. A keyed digest
shorter than 16 bytes is allowed (Python's and libsodium's rule) but is a
weak MAC. `digest()` does not
end a `Hasher`: feeding may go on, and asking twice answers the same
digest. A keyed BLAKE2b's state holds its key, so a `Hasher`'s state is
zeroed when its memory is given back, as a key's is (see Wiping), or at
once by `h.wipe()` (any later use FAULTS), and it is `@nocopy`;
`h.deepcopy()` forks a hasher, so two messages that share a prefix hash it once. Check a MAC
with `secrets.compare_digest`, never `==`.

## Interoperability

The bytes are libsodium's, so PyNaCl, Go's `x/crypto/nacl` and
`crypto/ed25519`, and libsodium itself read them. The nightly
`sodium_pynacl` check has PyNaCl open and verify what velo seals, boxes
and signs (on the VM and natively), and velo open and verify what PyNaCl
made; it also checks velo's kx session keys against PyNaCl's, verifies
PyNaCl's Argon2id stored hashes in velo and velo's in PyNaCl, pulls a
secretstream PyNaCl pushed and has PyNaCl pull one velo pushed, compares
password-derived keys with PyNaCl's and kdf subkeys with Python's
`hashlib.blake2b`, and holds velo's `hashlib` digests and `generichash` to
Python's `hashlib` and PyNaCl's `crypto_generichash`.

| velo | PyNaCl |
|---|---|
| `encrypt(key, msg, ad=ad)` | `n = ct[:24]`; `nacl.bindings.crypto_aead_xchacha20poly1305_ietf_decrypt(ct[24:], ad, n, key)` |
| `secretbox(key, msg)` | `SecretBox(key).decrypt(ct)` |
| `sign(sk, msg)` | `VerifyKey(pk).verify(msg, sig)` |
| `sign_combined(sk, msg)` | `VerifyKey(pk).verify(signed)` |
| `SignSecretKey.from_seed(s)` | `SigningKey(s)` |
| `box(msg, to=pk, sender=sk)` | `Box(PrivateKey(to_sk), PublicKey(sender_pk)).decrypt(ct)` |
| `seal(msg, to=pk)` | `SealedBox(PrivateKey(to_sk)).decrypt(ct)` |
| `BoxSecretKey.from_seed(s)` | `PrivateKey.from_seed(s)` |
| `KxSecretKey.from_seed(s)` | `nacl.bindings.crypto_kx_seed_keypair(s)` |
| `client_session(c, s_pk)` | `nacl.bindings.crypto_kx_client_session_keys(c_pk, c_sk, s_pk)` |
| `hash_password(pw)` | `nacl.pwhash.argon2id.str(pw)` |
| `verify_password(stored, pw)` | `nacl.pwhash.argon2id.verify(stored, pw)` |
| `derive_key_from_password(pw, salt, ops=o, memory=m)` | `nacl.pwhash.argon2id.kdf(32, pw, salt, opslimit=o, memlimit=m)` |
| `derive_bytes(k, i, ctx, n)` | `hashlib.blake2b(b"", digest_size=n, key=k, salt=i.to_bytes(8, "little"), person=ctx)` |
| `encryptor(key)`, `push(c, ad=a, final=f)` | `crypto_secretstream_xchacha20poly1305_init_pull(st, header, key)`, `..._pull(st, c, a)` (tag `TAG_FINAL` on the last) |
| `generichash(m, key=k, size=n)` | `nacl.hash.blake2b(m, digest_size=n, key=k.secret_bytes(), encoder=RawEncoder)` |
| `hashlib.blake2b(m, digest_size=n, key=k, salt=s, person=p)` | Python's `hashlib.blake2b(m, digest_size=n, key=k, salt=s, person=p).digest()` |

## `secrets`

The `secrets` module draws from the same OS source every key and nonce
does, and holds the constant-time compare:

| Task | Answers |
|---|---|
| `secrets.token_bytes(nbytes=32)` | `nbytes` random bytes |
| `secrets.token_hex(nbytes=32)` | the same, as hex (two digits a byte) |
| `secrets.compare_digest(a, b)` | whether two `bytes` are equal, in time that does not depend on where they differ; unequal lengths answer `False` |

Compare a MAC, a token or a hash with `compare_digest`, never with `==`.

## Limits and cost

What a hostile input can cost, and what stops it, is in
[hardening.md](../hardening.md) section 1.3: a stored password hash is
held to `max_memory`, `max_ops` and `max_lanes` before Argon2 runs; an
open reads its input once and answers at most the input; a secretstream
chunk costs its own bytes, and a stream has NO total cap (a reader that
must bound one counts what it pulled). At a park site (see Passwords)
Argon2 runs on the offload pool, so a password check does not stall
other tasks; elsewhere it runs in place on its scheduler thread.

`bench/sodium/` measures X25519 sessions (the vendored library has no
assembly), Argon2id and XChaCha20-Poly1305 throughput on both backends
against PyNaCl (`bench_sodium`, under `tools/bench_report.sh`).

## What comes next

Profile-set limits for `verify_password` come
with the hardening profiles. A post-quantum sealed box (X-Wing) is not in
this release: it waits for a standard format to interoperate with (gitea
#2198).
