<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Run profiles: `--profile=hardened|default|trusted` (gitea #2030)

## Current state (2026-12-05): design ruled, P1 landed

DEC-HARDEN-1 was ruled (b) by the user on 2026-12-05: one switch,
`--profile=hardened|default|trusted` (and `VELO_PROFILE`), that moves the
denial-of-service defaults of [hardening.md](hardening.md) together. The
same day the user ruled DEC-PROF-1..10 all (a), the recommendations of the
design round (section 8 records each). This document holds the ruled
design: which knobs each profile sets and to what (section 2), how a
profile reaches a default on both backends (section 3), how an emitted
program bakes one in (section 4), precedence (section 5), names (section
6) and the slice plan P1..P4 (section 7). No question is open.

P1, the seam, has landed: `velo/profile.h` (`velo_lib`), `--profile` /
`VELO_PROFILE` / the `--emit-exe` bake, `sys.profile()` on both backends,
and the hash level each profile names. No timeout or size default moves
yet: the knob table, `VELO_PROFILE_NONE` and the `velo_core` log setter
come with P2, the "family default" operand with P3, and hardening.md
names profiles from P4. Outside the knob table, gitea #2142 gave the
compiler's macro memory budget a figure per profile (section 2's second
row): the executable reads the profile once at start
(`apply_macro_memory`, `main.c`) and `--macro-memory-mb` overrides it; under
`trusted` it is none, since `trusted` removes the bounds whose only job is
defence (section 2). A slice landing against this design updates this
header.

## 1. What a profile is, and is not

A profile is a NAMED SET OF DEFAULTS, chosen once per process before the
program runs. It changes only what a call gets when it does not say:

- an explicit keyword at a call site ALWAYS wins (`serve(...,
  request_timeout=60000)` is 60 s under every profile);
- a profile never turns a bound into a fault or an error into a value: the
  error kinds and codes of hardening.md stay what they are; only the
  numbers move;
- `default` is exactly today's behaviour, bit for bit; a program run with no
  profile is a `default` program, and every existing test is a `default`
  test.

It is not a sandbox (that is `--file-root`) and not a capability system
(backlog #18).

## 2. The knobs and their values (DEC-PROF-1 (a), DEC-PROF-10 (a))

Every knob of hardening.md section 1 that is a keyword default today. The
fixed size caps (`http.max_header_bytes`, `max_body_bytes`,
`httpclient.max_response_bytes`, the parsers' depth caps) are module
constants, not keywords; a profile does not move them (DEC-PROF-4 (a)).

| Knob (where) | `hardened` | `default` (today) | `trusted` |
|---|---|---|---|
| hash level (`--hash`) | `container` | `process` | `fast` |
| a macro run's memory at compile time (`--macro-memory-mb`, gitea #2142) | 64 MiB | 256 MiB | none |
| `serve` `read_timeout` | 10 s | 30 s | 30 s |
| `serve` `write_timeout` | 10 s | 30 s | 30 s |
| `serve` `request_timeout` | 10 s | 30 s | None |
| `serve` `idle_timeout` | 5 s | 20 s | None (then `read_timeout`) |
| `serve` `max_open` | a quarter of `fd_limit`, 16..10000 | half of `fd_limit`, 16..10000 | 0 (no cap) |
| `mount` `max_queue` | 256 | 1024 | 0 |
| `mount` `ask_timeout` (hardened and trusted by analogy with `request_timeout`, to confirm before P2) | 10 s | 30 s | None |
| `httpclient` `io_timeout` | 10 s | 30 s | 30 s |
| `httpclient` `total_timeout` | 60 s | 300 s | None |
| websocket `io_timeout` (`ws_recv`, `ws_send_*`, `ws_ping`, `ws_close`, `ws_connect`, and `_tls`) | 10 s | 30 s | 30 s |
| `ws_recv` `message_timeout` | 30 s | 60 s | None |
| `ws_recv` `max_control_frames` | 16 | 64 | 0 |
| `ws_recv` `close_timeout` | 2 s | 5 s | 5 s |
| `ws_recv` `max_message_bytes` | 256 KiB | 1 MiB | 1 MiB |
| `subprocess.run` `max_output` | 16 MiB | 64 MiB | 0 |
| `fs.read_file` `max_bytes` | 64 MiB (DEC-PROF-2 (a)) | 0 (none) | 0 |
| `logging.basic_config` `max_message_bytes` | 4 KiB | 16 KiB | 16 KiB |
| `sodium.verify_password` `max_memory` / `max_ops` (a stored hash's Argon2id cost; DEC-SODIUM-10 (a), DEC-SODIUM-15) | 256 MiB / 4 | 1 GiB / 8 | 4 GiB / 16 |
| untimed `sock_write` / `sock_send` / `write_tls` | 10 s | 30 s | 30 s |
| untimed `connect` | 10 s | 30 s | 30 s |
| untimed `sock_read` / `read_tls` / `handshake_tls` / `accept` | none (DEC-PROF-3 (a)) | none | none |
| `Chan()` | unbounded (DEC-PROF-5 (a)) | unbounded | unbounded |

The `default` column is the code's today: `http.default_read_timeout_ms`,
`default_write_timeout_ms`, `default_request_timeout_ms`,
`default_idle_timeout_ms`, `_default_max_open()`, `mount`'s literal
`max_queue=1024` and
`ask_timeout=30s`; `httpclient.default_timeout_ms`,
`default_total_timeout_ms`; `websocket.default_recv_timeout_ms`,
`default_send_timeout_ms`, `default_message_timeout_ms`,
`default_max_control_frames`, `default_close_timeout_ms`,
`default_max_message_bytes`; `subprocess.default_max_output_bytes`;
`fs.read_file`'s literal `max_bytes=0`; `logging.basic_config`'s literal
`max_message_bytes=16384`; `VELO_LANG_SOCK_WRITE_DEFAULT_TIMEOUT_MS` and
`VELO_LANG_CONNECT_DEFAULT_TIMEOUT_MS` (`velo/lang/native.h`).

Fixed under every profile (DEC-PROF-10 (a)): `serve`'s `drain_timeout`
(`default_drain_timeout_ms`, 5 s) and the `httpclient` pool
(`default_max_idle`, `default_idle_ms`); they bound the program's own
cleanup and connection reuse, not an attacker.

Reasoning for the shape:

- **`hardened` tightens time and counts, never semantics.** Every value is a
  smaller number on a knob that already exists; nothing changes where a
  `send` parks or whether a call is fallible. The figures follow the usual
  small-API server (nginx's `client_header_timeout` / `client_body_timeout`
  60 s, `keepalive_timeout` 75 s are for general web; a public JSON API's
  requests take well under 10 s). `fs.read_file`'s 64 MiB is the one place
  `hardened` caps what `default` leaves open (F1); a program reading its
  own large data file under `hardened` passes `max_bytes` explicitly.
- **`trusted` removes the bounds whose only job is defence** (counts to 0,
  whole-exchange deadlines to None) and takes `fast` hashing, which is where
  the measurable speed is. It KEEPS the per-operation deadlines (each read
  and write, connect): those protect a trusted program from a dead peer
  (a crashed process, a cut cable), not from an attacker, and they cost a
  clock read only when a call parks.
- Neither profile moves the build switches (`VELO_ARCH_POPCNT`,
  `VELO_CONFIG_TINY`, Release): those are compile time, a profile is run
  time.

## 3. How a profile reaches a default, on both backends (DEC-PROF-8 (a))

**The table.** One process-wide table in the runtime (`velo_lib`, beside
`velo/hashkey.h`): `velo/profile.h` declares

```c
typedef enum velo_profile { VELO_PROFILE_DEFAULT, VELO_PROFILE_HARDENED,
                            VELO_PROFILE_TRUSTED } velo_profile_t;
typedef enum velo_profile_knob { VELO_PROFILE_KNOB_HTTP_READ_TIMEOUT_MS,
                                 ..., VELO_PROFILE_KNOB_COUNT }
    velo_profile_knob_t;
#define VELO_PROFILE_NONE INT64_MIN /* a knob whose value is None */
extern int64_t velo_profile_knobs[VELO_PROFILE_KNOB_COUNT];
```

`velo_profile_set(p)` copies one of three static rows into
`velo_profile_knobs` before the program runs; nothing writes it afterwards,
so readers need no synchronisation (the same once-before-start contract as
`velo_hash_state`). `velo_profile_current()` answers the profile in force
(`sys.profile()` reads it). The environment is read inside
`velo_hash_init` (`hashkey.c`, the same `velo_lib` layer), in the pass that
reads `VELO_HASH`: the load-time constructor runs it, and so does a
`velo --attach` daemon child, which resets `velo_hash_state.ready` so that
it reads the REQUEST's environment, `VELO_PROFILE` included. An embedder's
own `velo_profile_set` call comes after the constructor and wins over the
environment, as `velo_hash_set_level` does.

None is `VELO_PROFILE_NONE`, defined in `velo/profile.h` because `velo_lib`
cannot include `velo_lang_rt`'s io_timeout.h; io_timeout.h asserts
(`_Static_assert`) that its `VELO_LANG_TIMEOUT_NONE` is the same value. The
table is plain `int64_t`: no boxing, no tag.

A knob stores a number, never a formula. `max_open` depends on the
process's fd limit when `serve` runs, so its knob is the DIVISOR of
`fd_limit` (4 / 2 / 0, 0 = no cap) that `_default_max_open()` applies with
today's 16..10000 clamp.

**The pre-configuration log bound.** The 16 KiB that cuts a record before
any `basic_config` is `VELO_LOGGING_MAX_MESSAGE_DEFAULT`
(`velo/utils/log.h`), read in `velo_core`, which cannot read a `velo_lib`
table. `velo_profile_set` pushes the profile's value down through a
`velo_core` setter (the shape of `velo_log_set_level_from_string`), so a
`hardened` program that never calls `basic_config` is cut at 4 KiB too;
`basic_config`'s keyword reads the knob like any other.

**Stdlib keywords.** A keyword default today is a `const`
(`read_timeout: int | None = default_read_timeout_ms`) or a literal. It
becomes a call of one private `@native` read, the shape `max_open` already
has (`max_open: int = _default_max_open()`, which reads `os.fd_limit()` at
each call):

```velo
@native[module="sys", name="profile_knob"]
task _profile_knob(k: int) -> int

const _none: int = -9223372036854775807 - 1   # VELO_PROFILE_NONE

task _knob_ms(k: int) -> int | None:
    v: int = _profile_knob(k)
    if v == _none:
        return None
    return v
```

A default expression is evaluated only when the caller omits the keyword,
so an explicit keyword costs nothing new. An omitted one costs a native
call that indexes a static array: natively a direct C call into
`velo_lang_rt` (inlinable under LTO; a few ns), on the VM one native
dispatch. Every such call is on a path that then does socket I/O (a
syscall, microseconds), so the read is noise. That is the "table read where
the default is taken" the ruling asks for; no per-operation cost is added
(the deadline arithmetic is the same as today's). A knob is an `int`
constant (`const _K_HTTP_READ_TIMEOUT: int = 3`) mirrored by a
`_Static_assert` against the C enum, the pin pattern `tls.Step` uses.

**The public `default_*` constants stay** (DEC-PROF-6 (a)), holding the
`default` profile's values (they are documented API; removing them is a
breaking change for no gain). Their doc comments say "the `default`
profile's value". No slice of this design adds a reader for a knob's value
under the running profile; `sys.profile_value(name)` stays a later option
should a need appear.

**Builtin families.** The untimed write and connect defaults are compiled
in today: the VM pushes `VELO_LANG_SOCK_WRITE_DEFAULT_TIMEOUT_MS` /
`VELO_LANG_CONNECT_DEFAULT_TIMEOUT_MS` as a constant operand
(compiler_expr.c, compiler_expr_call.c) and the emitter writes the literal
(codegen_async_net.c `CG_WRITE_DEFAULT_TIMEOUT`, `CG_CONNECT_DEFAULT_TIMEOUT`).
Under a profile the operand becomes a marker meaning "the family default",
which the one reader, io_timeout.h, resolves from the table at the call's
start (the VM's SOCK_* / TLS_STEP opcodes and the emitted parks already go
through it). The marker is a second reserved operand beside
`VELO_LANG_TIMEOUT_NONE` (`INT64_MIN + 1`), so no new operand, no new
opcode, and the parity of the two backends is the existing one: both read
the same table through the same header.

**The hash level.** The profile sets the level only when nothing more
specific did: `--hash` / `VELO_HASH` / an emitted program's baked `--hash`
each win over the profile's level (section 5). The hash level is fixed once
anything hashes, so it is settled in three places, each before anything
hashes:

- `VELO_PROFILE`: `velo_hash_init` decides the profile first and takes its
  level when `VELO_HASH` is unset;
- `--profile` on the command line is parsed after the constructor, so
  `velo`'s main re-applies the level beside `apply_hash_options`
  (`src/velo/main.c`): the profile's level, unless `--hash` was given or
  `VELO_HASH` is set (re-checked with `getenv`, as
  `velo_hash_set_build_level` does, since `velo_hash_state` does not record
  where its level came from);
- a baked profile: section 4.

## 4. Baking a profile into an emitted program

Exactly as `--hash` ([security-hashing.md](security-hashing.md), H5):

- `velo --emit-exe --profile=hardened prog.velo` writes
  `#define VELO_CG_MAIN_PROFILE 1` into the unit (beside
  `VELO_CG_MAIN_HASH_LEVEL`, `src/velo/main_emit_exe.c`), and the
  generated `main` (`tests/system/codegen_driver.c`) calls
  `velo_profile_set_build(VELO_CG_MAIN_PROFILE)` BEFORE its
  `VELO_CG_MAIN_HASH_LEVEL` block, so a baked `--hash` then wins over the
  profile's level. `velo_profile_set_build` yields to `VELO_PROFILE` in
  the environment (a malformed one is reported on stderr and ignored, as
  `VELO_HASH`'s is), and like `velo_profile_set` moves the hash level only
  when `VELO_HASH` names none (`velo_hash_env_names_level`).
- `--emit-c` output takes no profile: its host's `main` decides (an
  embedder calls `velo_profile_set`, which wins over `VELO_PROFILE`).
- `--emit-lib`: the host process's `VELO_PROFILE`, read when the library
  loads.
- The CMake helper `velo_add_executable` (cmake/VeloApp.cmake) gets a
  `PROFILE` argument in the same slice that gives it `HASH` (gitea #2015
  item 3). The CMake route runs `velo --emit-c` and links the driver
  (cmake/VeloEmitExe.cmake), not `velo --emit-exe`, so both arguments
  become compile definitions on the driver (`VELO_CG_MAIN_HASH_LEVEL`,
  `VELO_CG_MAIN_PROFILE`), which it reads with `#if defined`.
- `velo --attach`: the profile is part of the run's options, so the daemon's
  program cache (which matches options and `VELO_` variables exactly) never
  serves a `hardened` run from a `trusted` process.

## 5. Precedence

From strongest to weakest, per knob:

1. an explicit keyword at the call site;
2. for the hash level only: `--hash`, then `VELO_HASH`, then an emitted
   program's baked `--hash`;
3. `--profile` on the `velo` command line;
4. `VELO_PROFILE` in the environment;
5. an emitted program's baked `--profile`;
6. `default`.

(3 over 4 matches `--hash` over `VELO_HASH`; 4 over 5 matches `VELO_HASH`
over a baked level: the operator of a built program can always move it.)

A program can read the profile it runs under (`sys.profile() -> str`), so a
library can log it or refuse to start a server under `trusted`; it cannot
change it (DEC-PROF-7 (a)).

## 6. Names (naming row R214, DEC-PROF-9 (a))

One row, R214 (assigned by main), taken in P1 for the whole family:

- `--profile=hardened|default|trusted`, `VELO_PROFILE`: the
  `--<noun>=<word>` shape of `--log-level=` and `--hash=` (R202), the
  variable named after its option by cli_options.spec's rule; R6 lowercase
  short words. The words are adjectives of the run ("a hardened run");
  `default` names today's behaviour. No collision: nothing in the CLI, the
  stdlib or the C API spells `profile` today. The known risk, `--profile`
  read as a profiler switch (gcc `-pg`, `python -m profile`), was weighed
  against `--posture=` and `--trust=` and ruled acceptable:
  `--profile=hardened` reads clearly in a unit file. Also rejected:
  `strict|normal|fast` (`fast` collides with `--hash=fast`, one knob of the
  profile, and says speed where the meaning is trust); `secure` (promises
  more than a set of defaults can).
- `sys.profile() -> str`: R7's bare getter `<x>()`; `sys` holds the
  process's facts (`args`, `getenv`, `has_library`). No setter (R7 pairs
  only when a setter exists).
- The C API `velo_profile_set`, `velo_profile_set_build`,
  `velo_profile_current`, `velo_profile_parse`, `velo_profile_name`,
  `velo_profile_hash_level`, `velo_profile_read_env` (P1),
  `velo_profile_knobs`, `VELO_PROFILE_KNOB_*`, `VELO_PROFILE_NONE` (P2), in
  `velo/profile.h`, the `velo_hash_*` shape of R202; the emitted define
  `VELO_CG_MAIN_PROFILE`, the twin of `VELO_CG_MAIN_HASH_LEVEL`.

## 7. Slice plan

Every slice pins on BOTH backends: a profile changes a default, so a pin
asserts the value a program sees under each profile (`sys.profile()` and an
observable bound), not only that the option parses. New cases follow the
new-case gate (gitea #1956): the slice's regression pin is a `# smoke:`
line, any other new case a `# pin:` in `tools/nightly_set.txt` behind a
`nightly-*` row of `tools/ladder_paths.tsv` whose globs are its code.

- **P1, the seam (landed).** `velo/profile.h` + `profile.c` in `velo_lib`
  (runtime, LGPL row in tools/check_spdx.areas), `VELO_PROFILE` read in
  `velo_hash_init` (`velo_profile_read_env`), the CLI row with `profile` added to
  `cli_env_read_by_runtime` (`src/velo/cli.c`, beside `hash` and
  `hash-seed`: else `cli_apply_env` reads `VELO_PROFILE` too, reports a
  malformed one twice and bakes an inherited one into an `--emit-exe`
  build unseen), the `--emit-exe` bake, `sys.profile()`,
  the hash-level coupling, naming row R214, NEWS. Pins: a unit test of the
  precedence table; a system row per profile word on both backends
  printing `sys.profile()`; a malformed `VELO_PROFILE` warns; the
  `--test` native runner inherits the profile. Every knob still reads its
  const: no behaviour moves yet except the hash level. The three knob rows
  and `VELO_PROFILE_NONE` move to P2, where their first reader lands.
- **P2, the stdlib keywords.** `http` (serve family, `mount`), `httpclient`,
  `websocket`, `subprocess`, `fs.read_file`, `logging` and `sodium`
  (`verify_password`'s and `needs_rehash`'s stored-hash caps, handed over
  by the sodium design's S9, DEC-SODIUM-15; `max_lanes` stays 1 and
  `hash_password`'s strength does not move) route their defaults through
  `_profile_knob`. Pins: per family, one cheap knob
  observed under `hardened` and `trusted` on both backends (`max_output`'s
  cap with a small writer; `max_queue` with a held resource;
  `max_control_frames` with a ping flood of 17), each a nightly case
  behind its module's wake row except the regression pin of the slice.
- **P3, the builtin families.** The "family default" operand in the VM
  compiler and the emitter, resolved in io_timeout.h. Pins: an untimed
  `sock_write` to a non-reading peer under `hardened` times out at 10 s
  (a CPU-bounded case, as `sock_write_parks` is), both backends;
  parity-asan on the new operand.
- **P4, docs and tools.** hardening.md gains the profile table and its
  checklists name it; security-hashing.md's table gains the profile row;
  CMake `PROFILE` (with #2015's `HASH`); NEWS.

P1 lands alone; P2 and P3 are independent after it.

## 8. Decisions

Ruled by the user on 2026-12-05, all (a) (DEC-PROF-10 later the same day):

- **DEC-PROF-1, the values: (a)** the table of section 2. Rejected: (b)
  `hardened` moves only the whole-exchange deadlines and the counts, the
  per-read and per-write ones stay 30 s; (c) values chosen per slice.
- **DEC-PROF-2, `hardened` caps `fs.read_file`: (a)** 64 MiB (F1 is the
  one size left open by default, and a hardened run is where a
  client-named path is likely). Rejected: (b) 0 under every profile.
- **DEC-PROF-3, untimed raw reads under `hardened`: (a)** they stay
  unbounded, `accept` and `handshake_tls` too (DEC-DOS-6's reasoning holds
  under any profile: a long-lived connection waiting for its peer is
  legitimate, and the protocol layers bound their own reads). Rejected:
  (b) 300 s.
- **DEC-PROF-4, fixed size caps: (a)** the module constants
  (`max_header_bytes`, `max_body_bytes`, `max_response_bytes`, the parser
  depths) are not profile knobs (they are already safe for a public server,
  and making them knobs is a separate API change per module). Rejected:
  (b) route them through the table.
- **DEC-PROF-5, `Chan()` under `hardened`: (a)** stays unbounded (a bound
  changes where `send` parks, which is semantics, the reason DEC-DOS-12
  kept it). Rejected: (b) a large default bound under `hardened`.
- **DEC-PROF-6, the public `default_*` constants: (a)** keep them, holding
  the `default` profile's values; no reader in this design
  (`sys.profile_value(name)` left open for later). Rejected: (b)
  deprecate them in favour of a reader.
- **DEC-PROF-7, a program's view: (a)** `sys.profile() -> str`, read only.
  Rejected: (b) also a setter usable before the first spawn; (c) nothing.
- **DEC-PROF-8, how a default is read: (a)** a run-time table read where
  the default is taken (section 3: one mechanism for the VM, a native
  program and an override by `VELO_PROFILE` at run time), compiled-in
  write and connect defaults resolved through io_timeout.h, no new opcode.
  Rejected: (b) fold the profile into the constants at compile time (zero
  cost per call, but a built program could no longer be moved by
  `VELO_PROFILE`, and `--emit-c` output would depend on the compiler's
  profile).
- **DEC-PROF-9, the option's name: (a)** `--profile` / `VELO_PROFILE` /
  `sys.profile()` / C `velo_profile_*`, naming row R214. Rejected: (b)
  `--posture`; (c) `--trust`.
- **DEC-PROF-10, the keyword defaults the drafted table left out: (a)**
  websocket's per-read and per-write `io_timeout` (every keyword that
  defaults to `default_recv_timeout_ms` or `default_send_timeout_ms`:
  `ws_recv`, `ws_send_*`, `ws_ping`, `ws_close`, `ws_connect` and their
  `_tls` forms) is a row with the values of the other
  per-operation deadlines (10 s / 30 s / 30 s), so `hardened` bounds a
  websocket read as it bounds a `serve` read; `serve`'s `drain_timeout`
  and the `httpclient` pool stay fixed. Rejected: (b) leave all three
  fixed; (c) route the drain bound and the pool too.
