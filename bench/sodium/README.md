<!-- SPDX-License-Identifier: GPL-2.0-only -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The sodium benchmark (docs/sodium-design.md section 11, slice S9)

How fast velo's `sodium` runs its three costly operations, natively and on
the VM, next to PyNaCl (the same libsodium, built by its wheel with its
assembly). velo vendors libsodium WITHOUT assembly (docs/sodium-design.md
section 2), so X25519 is the row to watch.

## Run it

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel
sh bench/sodium/run.sh                       # the report profile, build-rel
sh bench/sodium/run.sh --profile full        # five times the work, 3 trials
```

`tools/bench_report.sh` runs it too (the build's `bench/bench_sodium`
launcher). Numbers mean something only on an idle box
(`tools/idle_bench.sh`); the ctest case `bench_sodium_runs` runs the `gate`
profile and judges the exit status only, never a time.

## The rows

| Operation | One unit | Check value (equal for every contender) |
|---|---|---|
| `x25519` | a `crypto_kx` client session: one X25519 scalar multiplication and one BLAKE2b | the last session's `rx` |
| `argon2` | an Argon2id key derivation, 2 passes over 64 MiB, one lane; it times Argon2 itself, run in place (the program spawns no task, so no call is a park site): the hand-off to the offload pool is not measured | the derived key |
| `aead` | XChaCha20-Poly1305 over a 64 KiB chunk, a fresh nonce each | the bytes made |

Keys and inputs are fixed seeds, so every contender computes the same
check value; the runner fails when they differ.

## The contenders

| Contender | What it runs |
|---|---|
| `velo-native` | `bench_sodium.velo` lowered to C (`--emit-c`, the parity cflags at -O2) |
| `velo-vm` | `bench_sodium.velo` on the VM |
| `py-pynacl` | `py_contender.py` over `nacl.bindings` (a SKIP row without PyNaCl) |

## Results

Pending: the first numbers come from `tools/bench_report.sh` on an idle
box and are filed with the release's bench reports, not here.
