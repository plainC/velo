# TLS test fixtures (gitea #126 / C15)

`localhost.cert.pem` + `localhost.key.pem` — a **self-signed certificate and
its unencrypted private key, for TESTS ONLY**. Never serve anything real with
them: the key is public, it is in this repository, and anyone can impersonate
the certificate.

They are CHECKED IN rather than generated at test time, deliberately. A test
that shells out to `openssl req` is testing the box's openssl binary and its
default algorithm choices rather than velo, it fails differently on a machine
without that binary, and a 2048-bit key generation is not a cost worth paying
on every ladder run.

Generated once with:

```sh
openssl req -x509 -newkey rsa:2048 -nodes -days 36500 \
    -subj '/CN=localhost' \
    -addext 'subjectAltName=DNS:localhost,IP:127.0.0.1' \
    -keyout localhost.key.pem -out localhost.cert.pem
```

`-days 36500` (a century) so the suite does not acquire a hard expiry date; the
SAN entries are what let a client verify the name `localhost` as well as the
chain, which `tests/unit/test_tls_shim.c` and `examples/tls_echo.velo` both do
(`velo_tls_connect_begin` requires a hostname — verifying a chain without
checking the name it was issued for is the classic half-verification).

Read by:

- `tests/unit/test_tls_shim.c` — the C shim's own handshake, over a
  `socketpair`, waiting on the direction each `velo_tls_step_t` names. The path
  arrives as `VELO_TLS_FIXTURE_DIR` from CMake, so the test needs no assumption
  about ctest's working directory.
- `tests/system/run_tests.py`'s `tls_round_trip` row — `examples/tls_echo.velo`
  through `tools/parity.sh`, with these paths as the program's arguments
  (DEC-CLS-4(b): a certificate is a command-line argument, never compiled in).
