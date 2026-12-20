#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""PyNaCl as the oracle for velo's `sodium` module (gitea #2171 S3, S4, S6, S7, S8,
docs/sodium-design.md section 9): tools/sodium_pynacl.sh drives it.

    sodium_pynacl.py gen <prog.velo>      write the velo program, PyNaCl's
                                          answers embedded in it
    sodium_pynacl.py check <out>...       judge each run's output

`gen` seals, secretboxes, signs, boxes and sealed-boxes seeded messages
with PyNaCl and writes a velo program that opens, verifies and checks them,
and does the same to the same messages itself, with the kx session keys of
two seeded keys; velo verifies PyNaCl's Argon2id stored hashes and makes
its own, derives password keys and kdf subkeys; `check` opens and verifies
velo's output with PyNaCl (its pwhash verify and argon2id.kdf) and Python's
hashlib.blake2b (a kdf subkey: PyNaCl has no kdf); velo's `hashlib`
digests (SHA-256, SHA-512, salted and personalised BLAKE2b, one-shot and
streamed) and `sodium.generichash` against Python's hashlib and PyNaCl's
crypto_generichash; a secretstream PyNaCl pushes, pulled by velo, and
one velo pushes, pulled by PyNaCl. The seed makes the
messages and keys the same each run (PyNaCl's nonces, salts and ephemeral
keys are its own random ones). Exit: 0 agree, 1 a disagreement, 2 usage."""

import hashlib
import random
import sys

import nacl.bindings as nb
import nacl.public
import nacl.pwhash
import nacl.secret
import nacl.signing

SEED = 2171
SIZES = [0, 1, 15, 16, 17, 63, 64, 65, 255, 1000, 4096]


def cases():
    """The seeded keys and (message, ad) pairs, the same each run."""
    rng = random.Random(SEED)
    key = bytes(rng.randrange(256) for _ in range(32))
    seed = bytes(rng.randrange(256) for _ in range(32))
    pairs = []
    for n in SIZES:
        msg = bytes(rng.randrange(256) for _ in range(n))
        ad = bytes(rng.randrange(256) for _ in range(n % 23))
        pairs.append((msg, ad))
    return key, seed, pairs


def box_keys():
    """S4's seeded keys: PyNaCl's box key (alice), the seed of velo's (bob),
    and the kx client's and server's seeds."""
    rng = random.Random(SEED + 4)
    draw = [bytes(rng.randrange(256) for _ in range(32)) for _ in range(4)]
    alice = nacl.public.PrivateKey(draw[0])
    bob = nacl.public.PrivateKey.from_seed(draw[1])
    return alice, bob, draw[1], draw[2], draw[3]


def pw_cases():
    """S7's passwords, each with a seeded salt and a cheap Argon2id cost:
    (password, salt, ops, memory)."""
    rng = random.Random(SEED + 7)
    out = []
    for pw, ops, mem in [("", 1, 8192),
                         ("correct horse battery staple", 2, 8388608),
                         ("pässwörd ✓", 3, 1048576)]:
        salt = bytes(rng.randrange(256) for _ in range(16))
        out.append((pw, salt, ops, mem))
    return out


# kdf: (subkey id, context, size); the master key is cases()'s key.
KDF = [(0, "ctx_1234", 16), (1, "ctx_1234", 32), (1000003, "messages", 33),
       (2 ** 63 - 1, "messages", 48), (7, "zzzzzzzz", 64)]


def aead_seal(key, msg, ad):
    """PyNaCl's XChaCha20-Poly1305 with a fresh nonce prepended."""
    nonce = nb.randombytes(24)
    return nonce + nb.crypto_aead_xchacha20poly1305_ietf_encrypt(
        msg, ad, nonce, key)


def gen(path):
    key, seed, pairs = cases()
    sk = nacl.signing.SigningKey(seed)
    box = nacl.secret.SecretBox(key)
    alice, bob, bob_seed, kx_client, kx_server = box_keys()
    to_bob = nacl.public.Box(alice, bob.public_key)
    sealer = nacl.public.SealedBox(bob.public_key)
    rows = []
    for msg, ad in pairs:
        aead = aead_seal(key, msg, ad)
        tampered = bytearray(aead)
        tampered[len(tampered) // 2] ^= 0x80
        rows.append(
            '    Row("%s", "%s", "%s", "%s", "%s", "%s", "%s", "%s", "%s"),'
            % (msg.hex(), ad.hex(), aead.hex(), bytes(tampered).hex(),
               bytes(box.encrypt(msg)).hex(),
               sk.sign(msg).signature.hex(), bytes(sk.sign(msg)).hex(),
               bytes(to_bob.encrypt(msg)).hex(),
               bytes(sealer.encrypt(msg)).hex()))
    spk, _ = nb.crypto_kx_seed_keypair(kx_server)
    pws = []
    for pw, salt, ops, mem in pw_cases():
        stored = nacl.pwhash.argon2id.str(pw.encode(), opslimit=ops,
                                          memlimit=mem).decode()
        pws.append('    Pw("%s", "%s", "%s", %d, %d),'
                   % (pw, stored, salt.hex(), ops, mem))
    kdfs = ['    Kdf(%d, "%s", %d),' % k for k in KDF]
    ss = nb.crypto_secretstream_xchacha20poly1305_state()
    ss_header = nb.crypto_secretstream_xchacha20poly1305_init_push(ss, key)
    chunks = []
    for j, (msg, ad) in enumerate(pairs):
        tag = (nb.crypto_secretstream_xchacha20poly1305_TAG_FINAL
               if j == len(pairs) - 1 else
               nb.crypto_secretstream_xchacha20poly1305_TAG_MESSAGE)
        chunks.append('        "%s",' % nb.crypto_secretstream_xchacha20poly1305_push(
            ss, msg, ad or None, tag).hex())
    with open(path, "w", encoding="utf-8") as f:
        f.write(PROGRAM.format(key=key.hex(), seed=seed.hex(),
                               pk=bytes(sk.verify_key).hex(),
                               alice_pk=bytes(alice.public_key).hex(),
                               bob_seed=bob_seed.hex(),
                               kx_client=kx_client.hex(),
                               kx_server_pk=spk.hex(),
                               rows="\n".join(rows), pws="\n".join(pws),
                               kdfs="\n".join(kdfs),
                               ss_header=ss_header.hex(),
                               ss_chunks="\n".join(chunks)))
    print("sodium_pynacl: %d cases generated" % len(pairs))


def check(out_path):
    """Every line of one run's output, judged; a list of complaints."""
    key, seed, pairs = cases()
    sk = nacl.signing.SigningKey(seed)
    vk = sk.verify_key
    box = nacl.secret.SecretBox(key)
    alice, bob, _, kx_client, kx_server = box_keys()
    from_bob = nacl.public.Box(alice, bob.public_key)
    unsealer = nacl.public.SealedBox(alice)
    cpk, csk = nb.crypto_kx_seed_keypair(kx_client)
    spk, _ = nb.crypto_kx_seed_keypair(kx_server)
    rx, tx = nb.crypto_kx_client_session_keys(cpk, csk, spk)
    whole = {
        "pk": [bytes(vk).hex()],
        "boxpk": [bytes(bob.public_key).hex()],
        "kxpk": [cpk.hex()],
        "kx": [rx.hex(), tx.hex()],
    }
    bad = []
    seen = set()
    streamed = {}
    pws = pw_cases()
    with open(out_path, encoding="utf-8") as f:
        lines = f.read().splitlines()
    for line in lines:
        parts = line.split(" ")
        tag = parts[0]
        if tag in whole:
            seen.add(tag)
            if parts[1:] != whole[tag]:
                bad.append("velo's %s is not PyNaCl's" % tag)
            continue
        if len(parts) < 2 or not parts[1].isdigit():
            bad.append("unparsed line: %s" % line[:80])
            continue
        i = int(parts[1])
        val = parts[2] if len(parts) > 2 else ""
        if tag in ("pwok", "pw", "pwkey", "kdf"):
            seen.add((tag, i))
            bad.extend(check_derived(tag, i, val, pws, key))
            continue
        if tag in STREAM_TAGS:
            seen.add((tag, i))
            streamed[(tag, i)] = val
            continue
        if tag in HASH_TAGS:
            seen.add((tag, i))
            if i >= len(pairs) or val != hash_want(tag, pairs[i], key):
                bad.append("case %d %s: disagrees" % (i, tag))
            continue
        msg, ad = pairs[i]
        seen.add((tag, i))
        try:
            if tag == "opened":
                ok = val == "aead,secretbox,signed,verified,forged,box,sealed"
            elif tag == "box":
                ok = from_bob.decrypt(bytes.fromhex(val)) == msg
            elif tag == "sealed":
                ok = unsealer.decrypt(bytes.fromhex(val)) == msg
            elif tag == "aead":
                c = bytes.fromhex(val)
                ok = nb.crypto_aead_xchacha20poly1305_ietf_decrypt(
                    c[24:], ad, c[:24], key) == msg
            elif tag == "secretbox":
                ok = box.decrypt(bytes.fromhex(val)) == msg
            elif tag == "sig":
                vk.verify(msg, bytes.fromhex(val))
                ok = val == sk.sign(msg).signature.hex()
            elif tag == "signed":
                ok = vk.verify(bytes.fromhex(val)) == msg
            else:
                ok = False
                bad.append("unknown line: %s" % line[:80])
                continue
        except Exception as e:  # PyNaCl raises on a failed open
            ok = False
            bad.append("case %d %s: PyNaCl refused: %s" % (i, tag, e))
            continue
        if not ok:
            bad.append("case %d %s: disagrees" % (i, tag))
    for i in range(len(pairs)):
        for tag in ("opened", "aead", "secretbox", "sig", "signed", "box",
                    "sealed") + HASH_TAGS:
            if (tag, i) not in seen:
                bad.append("case %d %s: missing" % (i, tag))
    bad.extend(check_stream(streamed, pairs, key))
    for tag in whole:
        if tag not in seen:
            bad.append("the %s line is missing" % tag)
    for tag, n in (("pwok", len(pws)), ("pw", len(pws)),
                   ("pwkey", len(pws)), ("kdf", len(KDF))):
        for i in range(n):
            if (tag, i) not in seen:
                bad.append("%s %d: missing" % (tag, i))
    return bad


# S8's lines: velo's pulls of PyNaCl's stream (`sspull`, one per message,
# then `ssdone 0`), velo's own stream (`sshdr 0`, then `sspush` per message).
STREAM_TAGS = ("sspull", "ssdone", "sshdr", "sspush")


def check_stream(streamed, pairs, key):
    """S8's lines: a list of complaints. velo opened PyNaCl's stream to its
    messages and saw its end; PyNaCl opens velo's in order, the last chunk
    FINAL."""
    bad = []
    for i, (msg, _) in enumerate(pairs):
        if streamed.get(("sspull", i)) != msg.hex():
            bad.append("sspull %d: velo did not open PyNaCl's chunk" % i)
    if streamed.get(("ssdone", 0)) != "ok":
        bad.append("ssdone: velo did not see PyNaCl's final chunk")
    header = streamed.get(("sshdr", 0))
    if header is None:
        return bad + ["sshdr: missing"]
    st = nb.crypto_secretstream_xchacha20poly1305_state()
    nb.crypto_secretstream_xchacha20poly1305_init_pull(
        st, bytes.fromhex(header), key)
    for i, (msg, ad) in enumerate(pairs):
        c = streamed.get(("sspush", i))
        if c is None:
            bad.append("sspush %d: missing" % i)
            break
        try:
            m, tag = nb.crypto_secretstream_xchacha20poly1305_pull(
                st, bytes.fromhex(c), ad or None)
        except Exception as e:  # PyNaCl raises on a forged chunk
            bad.append("sspush %d: PyNaCl refused: %s" % (i, e))
            break
        final = tag == nb.crypto_secretstream_xchacha20poly1305_TAG_FINAL
        if m != msg or final != (i == len(pairs) - 1):
            bad.append("sspush %d: disagrees" % i)
    return bad


# S6's lines, one of each per message.
HASH_TAGS = ("sha256", "sha512", "b2", "b2s", "gh")


def hash_want(tag, pair, key):
    """The hex digest a hash line of S6 must show for one message: velo's
    BLAKE2b is sized 1 + len(msg) % 64, keyed by the seeded key, salted
    with the ad's first 16 bytes and personalised; `b2s` is the same fed in
    7-byte pieces; `gh` is generichash keyed by the seeded key."""
    msg, ad = pair
    if tag == "sha256":
        return hashlib.sha256(msg).hexdigest()
    if tag == "sha512":
        return hashlib.sha512(msg).hexdigest()
    if tag == "gh":
        return nb.crypto_generichash_blake2b_salt_personal(
            msg, digest_size=32, key=key).hex()
    size = 1 + len(msg) % 64
    want = hashlib.blake2b(msg, digest_size=size, key=key, salt=ad[:16],
                           person=b"velo-s6").hexdigest()
    padded = nb.crypto_generichash_blake2b_salt_personal(
        msg, digest_size=size, key=key, salt=ad[:16].ljust(16, b"\0"),
        person=b"velo-s6".ljust(16, b"\0")).hex()
    return want if want == padded else "python and pynacl differ"


def check_derived(tag, i, val, pws, key):
    """S7's lines: a list of complaints about one."""
    if i >= (len(KDF) if tag == "kdf" else len(pws)):
        return ["%s %d: no such case" % (tag, i)]
    if tag == "kdf":
        sid, ctx, size = KDF[i]
        want = hashlib.blake2b(b"", digest_size=size, key=key,
                               salt=sid.to_bytes(8, "little"),
                               person=ctx.encode()).hexdigest()
        return [] if val == want else ["kdf %d: disagrees" % i]
    pw, salt, ops, mem = pws[i]
    if tag == "pwok":
        return [] if val == "ok" else ["pwok %d: velo said %s" % (i, val)]
    if tag == "pwkey":
        want = nacl.pwhash.argon2id.kdf(32, pw.encode(), salt, opslimit=ops,
                                        memlimit=mem).hex()
        return [] if val == want else ["pwkey %d: disagrees" % i]
    # velo's own stored hash, at INTERACTIVE: PyNaCl verifies it.
    if not val.startswith("$argon2id$v=19$m=65536,t=2,p=1$"):
        return ["pw %d: not an INTERACTIVE hash: %s" % (i, val[:40])]
    try:
        nacl.pwhash.argon2id.verify(val.encode(), pw.encode())
    except Exception as e:  # PyNaCl raises on a mismatch
        return ["pw %d: PyNaCl refused: %s" % (i, e)]
    return []


PROGRAM = '''"""PyNaCl's answers, opened by velo; velo's, printed for PyNaCl.
Generated by tools/sodium_pynacl.py."""
import hashlib
import sodium


struct Row:
    """One message and what PyNaCl made of it, hex."""
    msg: str
    ad: str
    aead: str
    tampered: str
    secretbox: str
    sig: str
    signed: str
    box: str
    sealed: str


struct Pw:
    """A password, PyNaCl's Argon2id stored hash of it, a salt (hex) and
    the cost to derive a key at."""
    password: str
    stored: str
    salt: str
    ops: int
    memory: int


struct Kdf:
    """A kdf subkey to derive from the master key."""
    subkey_id: int
    context: str
    size: int


task verified(stored: str, password: str) -> str:
    """"ok", or why the stored hash did not verify."""
    match sodium.verify_password(stored, password):
        case sodium.CryptoError(_, c):
            return f"err{{c}}"
        case _:
            return "ok"


task unhex(s: str) -> bytes:
    """The bytes a lowercase hex string spells."""
    digits = "0123456789abcdef"
    mut out: List[int] = []
    for i in range(0, len(s), 2):
        out.append(digits.find(s[i]) * 16 + digits.find(s[i + 1]))
    return bytes(out)


task opened(k: sodium.SecretKey, pk: sodium.SignPublicKey,
            bob: sodium.BoxSecretKey, alice: sodium.BoxPublicKey,
            r: Row) -> str ! sodium.CryptoError:
    """What opened of PyNaCl's output, in order."""
    msg = unhex(r.msg)
    ad = unhex(r.ad)
    mut got: List[str] = []
    if sodium.decrypt(k, unhex(r.aead), ad=ad)! == msg:
        got.append("aead")
    if sodium.secretbox_open(k, unhex(r.secretbox))! == msg:
        got.append("secretbox")
    if sodium.open_signed(pk, unhex(r.signed))! == msg:
        got.append("signed")
    sodium.verify(pk, msg, unhex(r.sig))!
    got.append("verified")
    match sodium.decrypt(k, unhex(r.tampered), ad=ad):
        case sodium.CryptoError(_, c):
            if c == sodium.err_forged:
                got.append("forged")
        case _:
            got.append("TAMPERED-OPENED")
    if sodium.box_open(unhex(r.box), sender=alice, to=bob)! == msg:
        got.append("box")
    if sodium.seal_open(unhex(r.sealed), to=bob)! == msg:
        got.append("sealed")
    return ",".join(got)


task hashes(i: int, msg: bytes, ad: bytes, key: bytes, sk: sodium.SecretKey):
    """S6's lines for one message."""
    print(f"sha256 {{i}} {{hashlib.sha256_hex(msg)}}")
    print(f"sha512 {{i}} {{hashlib.sha512_hex(msg)}}")
    size = 1 + len(msg) % 64
    salt = ad[0:16]
    print(f"b2 {{i}} " + hashlib.blake2b_hex(msg, digest_size=size, key=key,
                                            salt=salt, person=b"velo-s6"))
    mut h = hashlib.blake2b_hasher(digest_size=size, key=key, salt=salt,
                                   person=b"velo-s6")
    mut at: int = 0
    while at < len(msg):
        h.update(msg[at:at + 7])
        at = at + 7
    print(f"b2s {{i}} {{h.hexdigest()}}")
    print(f"gh {{i}} {{sodium.generichash(msg, key=sk).hex()}}")


task main() -> None ! sodium.CryptoError:
    """One line per check."""
    k = sodium.SecretKey.from_bytes(unhex("{key}"))!
    sk = sodium.SignSecretKey.from_seed(unhex("{seed}"))!
    pk = sodium.SignPublicKey.from_bytes(unhex("{pk}"))!
    print(f"pk {{sk.public_key.to_bytes().hex()}}")
    bob = sodium.BoxSecretKey.from_seed(unhex("{bob_seed}"))!
    alice = sodium.BoxPublicKey.from_bytes(unhex("{alice_pk}"))!
    print(f"boxpk {{bob.public_key.to_bytes().hex()}}")
    c = sodium.KxSecretKey.from_seed(unhex("{kx_client}"))!
    server = sodium.KxPublicKey.from_bytes(unhex("{kx_server_pk}"))!
    print(f"kxpk {{c.public_key.to_bytes().hex()}}")
    keys = sodium.client_session(c, server)
    rx = keys.rx.secret_bytes().hex()
    tx = keys.tx.secret_bytes().hex()
    print(f"kx {{rx}} {{tx}}")
    rows: List[Row] = [
{rows}
    ]
    for i in range(len(rows)):
        r = rows[i]
        msg = unhex(r.msg)
        print(f"opened {{i}} {{opened(k, pk, bob, alice, r)!}}")
        print(f"box {{i}} {{sodium.box(msg, to=alice, sender=bob).hex()}}")
        print(f"sealed {{i}} {{sodium.seal(msg, to=alice).hex()}}")
        print(f"aead {{i}} {{sodium.encrypt(k, msg, ad=unhex(r.ad)).hex()}}")
        print(f"secretbox {{i}} {{sodium.secretbox(k, msg).hex()}}")
        print(f"sig {{i}} {{sodium.sign(sk, msg).hex()}}")
        print(f"signed {{i}} {{sodium.sign_combined(sk, msg).hex()}}")
        hashes(i, msg, unhex(r.ad), unhex("{key}"), k)
    pws: List[Pw] = [
{pws}
    ]
    for i in range(len(pws)):
        p = pws[i]
        print(f"pwok {{i}} {{verified(p.stored, p.password)}}")
        h = sodium.hash_password(p.password)
        print(f"pw {{i}} {{h}}")
        pk = sodium.derive_key_from_password(p.password, unhex(p.salt),
                                             ops=p.ops, memory=p.memory)
        print(f"pwkey {{i}} {{pk.secret_bytes().hex()}}")
    master = sodium.KdfKey.from_bytes(unhex("{key}"))!
    kdfs: List[Kdf] = [
{kdfs}
    ]
    for i in range(len(kdfs)):
        d = kdfs[i]
        sub = sodium.derive_bytes(master, d.subkey_id, d.context, d.size)
        print(f"kdf {{i}} {{sub.hex()}}")
    mut sd = sodium.decryptor(k, unhex("{ss_header}"))!
    chunks: List[str] = [
{ss_chunks}
    ]
    for i in range(len(chunks)):
        pt = sd.pull(unhex(chunks[i]), ad=unhex(rows[i].ad))!
        print(f"sspull {{i}} {{pt.hex()}}")
    sd.finish()!
    print("ssdone 0 ok")
    mut se = sodium.encryptor(k)
    print(f"sshdr 0 {{se.header().hex()}}")
    for i in range(len(rows)):
        r = rows[i]
        last = i == len(rows) - 1
        c = se.push(unhex(r.msg), ad=unhex(r.ad), final=last)
        print(f"sspush {{i}} {{c.hex()}}")
'''


def main(argv):
    if len(argv) == 3 and argv[1] == "gen":
        gen(argv[2])
        return 0
    if len(argv) >= 3 and argv[1] == "check":
        rc = 0
        for out in argv[2:]:
            bad = check(out)
            for b in bad[:10]:
                print("sodium_pynacl: %s: %s" % (out, b))
            if bad:
                rc = 1
            else:
                print("sodium_pynacl: %s: PyNaCl agrees" % out)
        return rc
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
