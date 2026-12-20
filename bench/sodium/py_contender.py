# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""The sodium benchmark's Python contender (bench/sodium/README.md):
PyNaCl's bindings run the operation bench_sodium.velo runs, over the same
keys and inputs, and print one SODIUMBENCH row in its shape, so the runner
can hold the check values to each other.

    python3 -I py_contender.py <x25519|argon2|aead> <n>

Exit 3 when PyNaCl is not installed, 1 on a usage error.
"""

import os
import resource
import sys
import time


def peak_kb():
    r = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
    return r // 1024 if sys.platform == "darwin" else r


def seed(first):
    return bytes((first + i) % 256 for i in range(32))


def x25519(nb, n):
    cpk, csk = nb.crypto_kx_seed_keypair(seed(0))
    spk, _ = nb.crypto_kx_seed_keypair(seed(100))
    last = b""
    for _ in range(n):
        rx, _ = nb.crypto_kx_client_session_keys(cpk, csk, spk)
        last = rx
    return last.hex()


def argon2(nb, n):
    salt = seed(7)[:16]
    last = b""
    for _ in range(n):
        last = nb.crypto_pwhash_alg(32, b"correct horse battery staple",
                                    salt, 2, 64 * 1024 * 1024,
                                    nb.crypto_pwhash_ALG_ARGON2ID13)
    return last.hex()


def aead(nb, n):
    key = seed(50)
    msg = bytes(i % 251 for i in range(65536))
    total = 0
    for _ in range(n):
        nonce = os.urandom(24)
        c = nb.crypto_aead_xchacha20poly1305_ietf_encrypt(msg, None, nonce,
                                                          key)
        total += len(nonce) + len(c)
    return str(total)


def main():
    if len(sys.argv) != 3 or not sys.argv[2].isdigit():
        print("usage: py_contender.py <x25519|argon2|aead> <n>")
        return 1
    op, n = sys.argv[1], int(sys.argv[2])
    ops = {"x25519": x25519, "argon2": argon2, "aead": aead}
    if op not in ops:
        print("py_contender: unknown operation %s" % op)
        return 1
    try:
        import nacl.bindings as nb
    except ImportError:
        print("SKIP PyNaCl is not installed")
        return 3
    t0 = time.monotonic_ns()
    check = ops[op](nb, n)
    ms = (time.monotonic_ns() - t0) // 1000000
    print("SODIUMBENCH op=%s n=%d check=%s ms=%d peak_kb=%d"
          % (op, n, check, ms, peak_kb()))
    return 0


if __name__ == "__main__":
    sys.exit(main())
