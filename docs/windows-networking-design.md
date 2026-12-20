<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Windows networking — design round (gitea #129)

## Current state (2026-11-27): S1-S5 LANDED (ipc + io arms; test/runner sweep; TLS; trust store; the MSVC pass on real Windows); #129 closed 2026-10-14

S1 shipped (DEC-129-1..11 ruled 2026-10-12, every recommendation taken):
`ipc.c` has a Winsock TCP arm (AF_UNIX stays a -1 refusal), `velo_ipc_pair`
is public on both platforms, `io.c` is ONE platform-neutral registry over a
five-static backend (POSIX `poll` + self-pipe; Windows `WSAPoll` + a
`velo_ipc_pair` wakeup), and `velo_core` links `ws2_32` (`--link-libs`
prints `-lws2_32` on Windows unconditionally). Pin: `examples/tcp_echo.velo`
under wine answers rc 24 (was a silent `0`); `test_ipc` 18/24 on Windows,
`test_io_multiplexing` whole; `win_unit_tests` runs a NAMED list of
integration binaries.

S2 shipped (the sweep): the three park fixtures run on Windows over
`velo_ipc_pair`; `test_lang_vm`'s socket group is on (only AF_UNIX
`socket_echo` stays `!_WIN32`); `NEEDS_POSIX_SOCKETS` is gone (`echo_server`
is the one row in `NEEDS_AF_UNIX`). DEC-129-10: `http_hello` and
`classifier_serve` no longer key on `TARGET_WINDOWS`; `classifier_serve.velo`
gained `--plain`, run on both backends everywhere (VM only under wine).

S3 shipped (TLS, DEC-129-7/-8): `find_package(OpenSSL)` runs on Windows
too (MinGW finds `tools/mingw_deps.sh`'s static 3.5.9; MSVC/vcpkg by
construction; the S5 pass on real Windows verified it). The static libcrypto's undeclared system libs
(`ws2_32 crypt32 gdi32 user32 advapi32`) are appended to `OpenSSL::Crypto`'s
INTERFACE (on `velo_lib` they were de-duplicated BEFORE libcrypto.a →
undefined `gai_strerrorA`); `velo --link-libs` prints `-lws2_32 -lcrypt32`
after `-lcrypto` for a TLS program (measured: gdi32 unneeded). `tls.c` is
the same arm with two `_WIN32` seams: the mode (FIONBIO via
`velo_ipc_set_[non]blocking`, a "was blocking" shadow restored as blocking)
and the peer-close twin (`WSAECONNRESET/ABORTED/SHUTDOWN` via
`WSAGetLastError`, cleared before each step). `test_tls_shim` (12 cases, +1
new: a mid-handshake RESET is a peer close — the only shape that reaches the
system-error path; read/write `_ex` failures take the EOF arm) runs under
`win_unit_tests` over `velo_ipc_pair`, with a SO_RCVTIMEO peek probe for the
unreadable mode. Wine rows on: `tls` (VM: `tls_echo.velo` → the two lines,
rc 69), `link_libs`' TLS row, `classifier_serve`'s HTTPS mode (VM). Native
`tls_echo` cross-compiled with MinGW also answers 69 under wine (by hand; no
gate compiles C for the cross target). Teeth (copy, under wine): dropping the
WSAE* codes or the WSAGetLastError fallback fails the reset case; dropping
the FIONBIO call wedges the handshake.

Found while landing S1 (measured under wine 10): a WSAPoll set holding one
closed socket AND a live one returns 0 with the dead slot flagged
`POLLNVAL` (real Windows fails the whole call `WSAENOTSOCK`); the backend
scans `revents` on a 0 return too, so both shapes wake the stale waiter.
The whole-call-failure sweep itself is only reachable on real Windows, so no wine pin covers it.

S4 shipped (trust store, DEC-129-9 ruled: load the Windows ROOT store by
default): `tls.c` gained `velo_tls_client_ctx_system_new()` (Windows:
`CertOpenSystemStoreA(0,"ROOT")` -> `CertEnumCertificatesInStore` ->
`d2i_X509` -> `X509_STORE_add_cert` into the context's own store; POSIX: a
refusal with a message, there trust is a PEM bundle), its named-store twin
`velo_tls_client_ctx_system_store_new` (the test seam) and
`velo_tls_ctx_trust_count`; an empty/unreadable store is NULL + message, never
a trust-nothing context. The precedence lives in ONE place, `httpclient.velo`'s
`_tls_ctx`: explicit `ca` > `$SSL_CERT_FILE` (replaces the defaults; set but
unreadable = err_tls) > the OS store (`tls.system_roots_context`; an empty store falls through) > PEM
bundle probing (finds nothing on Windows) > err_tls. Measured: wine 10's ROOT store holds 125
certificates. Pins (`test_tls_shim`, under `win_unit_tests`): ROOT loads >= 1
anchor; a client context from a PRIVATE system store holding the fixture
certificate completes a handshake against the fixture server (a chain anchored
in a system store verifies), an empty store is refused. Teeth: skipping
`X509_STORE_add_cert` fails both. POSIX unchanged (`httpclient_system_roots*`).

Before S1 (the census below describes that tree) `ipc.c`/`io.c` were stubs
on `_WIN32`, and before S3 `tls.c` had no Windows arm.

S5 shipped (2026-10-14, on real Windows: MSVC x64-Debug, vcpkg libffi and
OpenSSL): the TLS shim, the ROOT store (43 anchors) and 135/135 ctest. Since
then MSVC links a generated `.def`, so host `@extern`s resolve (the former
`tls.velo` residue is gone), and an MSVC + vcpkg build runs the full suite and
native codegen: docs/dev/windows-and-wine.md has the current MSVC story.

**S5 checklist (maintainer, real Windows / MSVC; the outcome follows it):** 3.4 plus vcpkg
`find_package(OpenSSL)`, `tls.c`'s `<winsock2.h>`/`<wincrypt.h>`-after-OpenSSL
include order, `test_tls_shim`'s SO_RCVTIMEO mode probe on a real stack, the
real Windows ROOT store's contents (`test_tls_system_roots_entry_point_per_
platform` prints the anchor count) and a real `https://` fetch to a public site
with `ca` omitted (the end-to-end the wine pins cannot give); the velo-level
precedence branch (`$SSL_CERT_FILE` beats ROOT, ROOT is consulted when unset)
has no wine pin yet — pin the pair `SSL_CERT_FILE=<fixture CA>` succeeds and
unset gives `err_tls` (until the fixture is injected into ROOT); and real Windows ships a PARTIAL ROOT store, fetching
missing roots on demand inside `CertGetCertificateChain` (OpenSSL never calls
it) and keeping a `Disallowed` store / per-root EKU limits OpenSSL ignores, so
a public fetch may fail on a fresh box with correct code.

S5's outcome (#129's closing comment, 2026-10-14; MSVC x64-Debug, vcpkg libffi
and OpenSSL, 135/135 ctest): vcpkg OpenSSL is found and the TLS shim compiles
and links; `test_tls_shim` passes (ROOT store 43 anchors, chain anchoring,
round trip, fill); `httpclient.get("https://example.com/")` with `ca` omitted
answers 200 from the Windows ROOT store; the precedence holds on real Windows:
an empty `$SSL_CERT_FILE` PEM makes the same fetch fail ("no certificate or crl
found"), so the variable REPLACES the system store; HTTPS serving on the VM
(`classifier_serve_vm_*`), `cores_https_*` and `tls_round_trip` pass, and the
cores group (sub-millisecond naps) is green. Follow-ups: #511, #515, #516.

## 1. Census (measured)

### 1.1 The runtime stubs

| File | POSIX arm | Windows arm today |
|---|---|---|
| `src/velo/core/ipc.c` | AF_UNIX listen/connect (+ `_rooted`), dual-stack TCP listen, `getaddrinfo` connect, accept, `poll_in`/`poll_out`, framed send/recv, raw read/write/`write_once`, `set_nonblocking`/`set_blocking`, `shutdown_write`, close — all on `int` fds via `read`/`write`/`poll`/`fcntl` | 19 functions, each `return -1` or no-op (`#else /* _WIN32: shell stays in-process */`, lines 473–625) |
| `src/velo/core/io.c` | waiter registry (grown on demand), `velo__io_wait` / `_timeout`, cancel, `has_io`, `io_poll` over a `pollfd` snapshot + the wakeup self-pipe slot, `io_init` (`pipe()` + `O_NONBLOCK` + `FD_CLOEXEC`), `io_fini` (unregister → `velo_nursery_teardown_scopes` → release unwinding ref → release), `wakeup_signal` (1-byte `write`) | `velo__io_wait`/`_timeout` raise `VELO_ERROR_NOT_IMPLEMENTED` and return `FAILURE`; cancel/poll/signal no-ops; `has_io` false; `io_init` sets `wakeup_pipe[] = -1`; `io_fini` zeroes the count (lines 388–467) |
| `src/velo/core/file.c` | cooperative reader parks via `VELO_TASK_IO_WAIT` on `EAGAIN` (line 602) | a FULL arm (backlog #54): CRT `_open/_read/_write/_close`, `_O_BINARY`, blocking descriptors — `VELO_FILE_WOULDBLOCK` never occurs, so nothing parks (lines 940–1684). Unaffected by this epic |
| `src/velo/lib/tls.c` | OpenSSL arm under `VELO_LIB_HAVE_TLS`; saves/restores the fd's `fcntl` flags; recognises a peer close from `errno`/the OpenSSL queue | NO Windows arm, and none is ever reached: `src/CMakeLists.txt:108` `if(NOT WIN32) find_package(OpenSSL)`, so a Windows build always compiles the not-supported stub |
| `src/velo/shell/shell.c`, `apps/debug_repl.c`, `apps/debug_dap.c`, `lang/file.c` | their own `poll(STDIN)` readiness checks | blocking fallback (`return true`) / `--dap` refused (DEC-D3-WINDOWS) / `velo_lang_file_wait_readable` returns false. These do NOT go through io.c and are out of this epic's scope |

Who calls into the two stubs (every site, so S1 knows its consumers):
`velo_ipc_*` — `src/velo/lang/native.c` (the VM's `listen`/`connect`/
`accept`/`sock_*` natives), `vm_ops_io.inc` + `vm.c` (the park sites,
`VM_OUTCOME_IO_WAIT` → `velo__io_wait[_timeout]`, 8 sites), the C backend's
`include/velo/lang/cgsock.h` + `cgtls.h` + `codegen_async.c` (emits
`return VELO_TASK_IO_WAIT(...)` at 8 sites), `src/velo/core/file.c`,
`main.c` (the `--shell` rendezvous socket), `shell_server.c`/`shell_client.c`,
`lib/tls.c` (the fd mode). `velo_scheduler_io_*` — `engine.c` (tick 1b
non-blocking poll; Level-3 idle poll with QSBR offline; shutdown wakeup),
`scheduler.c` (init/fini/queue-task wakeup), `future.c`, `task_pipeline.c`
(the cancel set: `io_cancel` + `timer_cancel` + `future_cancel` at
`task_pipeline.c:1134`), `timer.c`. None of these consumers is
platform-specific; they all become live on Windows the moment the two
arms exist. The emitted C `#include`s no POSIX header (measured: no
`<poll.h>`/`<unistd.h>`/`<sys/socket.h>` in `codegen*.c` or `cg*.h`), so a
generated socket program compiles on Windows once `ipc.h`'s arm links.

### 1.2 What the language surface does on Windows today (under wine)

| Program | Linux | wine (MinGW `velo.exe`) | Why |
|---|---|---|---|
| `examples/tcp_echo.velo` | `echo: hello tcp` / `24`, rc 24 | `0`, rc 0 | `listen(0)` → `velo_ipc_listen_tcp` = -1 → `IoError` (code 1501) handled by the program; SILENT WRONG ANSWER |
| `examples/http_hello.velo` | `HTTP/1.1 200 OK` … `1` | `0`, rc 0 | same |
| `examples/tls_echo.velo` | round trip | `runtime error: @extern is not executable: this build has no libffi`, rc 1 | `tls.velo`'s rows are `@extern` host symbols; this cross build has no target libffi |

The error surface the Windows arm must preserve is coarse and already
platform-neutral: `-1` returns map to five velo codes (`VELO_ERROR_SOCKET_
CONNECT`=1500, `_LISTEN`=1501, `_READ`, `_WRITE`, `_READ_TIMEOUT`/
`_WRITE_TIMEOUT`; `types.h:227–247`), `IoError.code` carries the VELO code,
never `errno` (measured: no `strerror`/`errno` read in `native.c`,
`vm_ops_io.inc`, `cgsock.h`, `socket.c`). `errno` is inspected in exactly
three places: `EINTR` retry loops (ipc.c), `EAGAIN`/`EWOULDBLOCK` in
`velo_ipc_write_once` (the poll-then-write race, reported as 0 bytes), and
`tls.c`'s peer-close recognition.

### 1.3 Test census

Unit (`tests/unit/CMakeLists.txt` + in-file guards):
- `test_ipc.c`: 23 cases, 2 run on Windows (the pure framing helpers); 21
  are `#if !defined(_WIN32)` — 13 use `socketpair(AF_UNIX)` fixtures, 2 use
  `listen_tcp(0)`/`connect_tcp`, 1 pins `SIGPIPE`, 6 are `--file-root`
  AF_UNIX rooted cases (symlink/`realpath`, stay POSIX).
- `test_lang_vm.c`: 11 RUN_TEST rows guarded (`connect_missing_ioerror`,
  `listen_port_in_use_ioerror`, `sock_path_too_long_faults`, `socket_echo`,
  `socket_tcp_echo`, the two `bytes` socket faults, plus 4 `ValueError`
  cases that merely sit inside the same guard block).
- `test_tls_shim.c`: DROPPED from the build on `WIN32` (CMake line 41; it
  uses `socketpair` + `poll` directly). `test_lang_codegen.c`: the whole
  harness is compiled out on Windows (it execs a C compiler); its 146
  socket `@case`s in `codegen.velo` are therefore not a Windows concern.
- `test_pipeline.c` (`UNWIND_PARK_IO`, a `pipe()`), `test_parked_task_
  teardown.c` (`PARK_IO`, a `pipe()`; 2 cases), `test_timer_timeout.c`
  (2 cases, `socketpair`), `test_io_multiplexing.c` (the whole file;
  Windows arm is one `TEST_IGNORE`).
- Integration dropped on WIN32: `test_shell.c` (pipe/dup2 stdio),
  `test_shell_server.c` (AF_UNIX + fork). Unchanged by this epic.

Lang cases touching sockets (`@case`s whose body calls `listen`/`connect`/
`accept`/`sock_*`/`*_tls`): `codegen.velo` 146 of 2389, `typecheck.velo` 38
of 1304 (checker-only, run everywhere already), `vm.velo` 7 of 258,
`cancel_plan.velo` 2, `escape.velo` 1. Examples: 11 socket programs
(`tcp_echo`, `echo_server`, `raw_socket`, `socket_accept_if`,
`socket_owner_child`, `socket_write_after_close`, `http_hello`,
`http_routes`, `tls_echo`, `classifier_serve`, `sqlite3` — the last only via
a `connect` string match, not a socket). Stdlib: `http.velo` (3223 lines),
`httpclient.velo` (642), `tls.velo` (358) — nothing in them is
platform-specific.

System runner (pre-S2; `tests/system/run_tests.py`, keyed on `TARGET_WINDOWS`):
- `NEEDS_POSIX_SOCKETS` = 8 rows: `lang_example_{echo_server, tcp_echo,
  socket_accept_if, socket_owner_child, raw_socket, http_hello,
  http_routes, socket_write_after_close}`.
- Whole groups skipped on Windows (of the 24 `--list-groups` names):
  `shell`, `head_stdin`, `debug_shell` (the AF_UNIX `--shell` server),
  `codegen_parity`, `emit_check` (exec a C compiler), `dap`, `dap_exec`,
  `dap_inspect` (stdio transport), `http_hello` (python client + curl),
  `classifier_serve` (curl). `tls` and `link_libs` skip on
  `--have-tls=0`, which the cross build's CMakeCache always says today.
- The wine gates: `win_unit_tests` runs every unit `.exe` (71 today) and
  `win_system_tests` runs the corpus in 5 caged shards with
  `--target=windows --host-wine --have-*` read from
  `build-win/CMakeCache.txt`. Under wine the socket rows are reachable in
  principle: wine sockets ARE host sockets, so a host-side python/curl
  client can talk to a `velo.exe` listener (section 3.3).

### 1.4 Toolchain facts (this box)

- `/usr/x86_64-w64-mingw32/lib/libws2_32.a`, `winsock2.h`, `ws2tcpip.h`
  present; `WSAPoll` declared (MinGW's `_mingw.h` defaults `_WIN32_WINNT`
  to `0xa00`, so no define is needed; MSVC needs `_WIN32_WINNT >= 0x0600`,
  which every supported SDK already sets).
- NO OpenSSL and NO libffi for the MinGW target (`ls /usr/x86_64-w64-
  mingw32/lib | grep -i 'ffi\|ssl\|crypto'` → only the unrelated
  `libw3ssl.a`). docs/dev/windows-and-wine.md's libffi recipe has not been
  applied on this box; the TLS slice needs both (2.4).
- The cross configure reports `VELO_HAVE_TLS=0`, `VELO_HAVE_FFI=0`,
  `VELO_HAVE_SQLITE3=0`; it builds clean (2 warnings, rc 0, `-j4`).
- wine 10.0 implements `WSAPoll` over the host's `poll`, which is why the
  caveats in 1.5 marked "host semantics" cannot be verified here.

### 1.5 The Winsock probe (throwaway, MinGW-compiled, run under wine)

Every behaviour S1's design leans on, measured; "host semantics" marks a
row where wine answers with Linux's rule and real Windows is documented to
differ (section 3.4 sends those to the maintainer's box).

| Probe | Result under wine | Design consequence |
|---|---|---|
| `WSAStartup(2.2)` | ok | lazy once-per-process init (2.1) |
| loopback pair (listen `127.0.0.1:0` → connect → accept → close listener) | ok; SOCKET values 56 and 64 | `velo_ipc_pair` (2.1); handles fit an `int` with a guard (DEC-129-1) |
| `ioctlsocket(FIONBIO)` both ends | ok | `set_nonblocking`/`set_blocking` |
| `WSAPoll(POLLRDNORM, 0ms)` idle pair | 0 | non-blocking tick poll works |
| 1-byte `send` then `WSAPoll(…,1000)` | r=1, `revents=0x100` (POLLRDNORM) | the wakeup signal shape |
| drain `recv` ×2 | 1, then `-1`/`WSAEWOULDBLOCK` (10035) | drain-until-WOULDBLOCK, the POSIX `EAGAIN` twin |
| `events = POLLIN` (= RDNORM\|RDBAND) | accepted | but the arm will spell `POLLRDNORM`/`POLLWRNORM` (MS docs; `POLLPRI` is `WSAEINVAL`) |
| peer `closesocket` → `WSAPoll` | r=1, `POLLHUP` only (no RDNORM) | wake mask must include `POLLHUP` (it does on POSIX too) |
| `recv` after peer close | 0 (EOF) | `velo_ipc_read`'s EOF contract holds |
| `AF_INET6` + `IPV6_V6ONLY=0` + bind `[::]:0` + IPv4 client | ok, ephemeral port read back via `getsockname` | the dual-stack listener and #240's `sock_port` mirror directly |
| `WSAPoll` on the listener after a connect | r=1, `POLLRDNORM` | accept-readiness park works |
| `shutdown(SD_SEND)` → peer `recv` | 0 | `velo_ipc_shutdown_write` (#255's FIN-before-close) |
| second bind on a LIVE port with `SO_REUSEADDR` | refused, `WSAEACCES` (10013) — host semantics | real Windows ALLOWS it (port hijack); use `SO_EXCLUSIVEADDRUSE` (DEC-129-4), refused `WSAEADDRINUSE` (10048) here |
| non-blocking `connect` to a closed port, then `WSAPoll(POLLWRNORM, 2s)` | `WSAEWOULDBLOCK` at connect; poll r=1 `POLLERR`, `SO_ERROR`=10061 — host semantics | real Windows before 10 2004 reports NOTHING here (the documented WSAPoll bug). Not reached by v1: velo's `connect` is BLOCKING (`velo_ipc_connect_tcp`); a future connect-deadline (#160 pass 2) must use `select`'s except set or `ConnectEx`, not WSAPoll |
| `WSAPoll` on a non-socket handle | r=-1, `WSAENOTSOCK` (10038), `revents=POLLNVAL` | the WHOLE call fails (POSIX `poll` returns the count with POLLNVAL set). The backend must validate at registration and treat `WSAENOTSOCK` as "sweep POLLNVAL entries and wake them" (2.2, DEC-129-6) |
| `getsockopt(SO_TYPE)` on a non-socket | -1, `WSAENOTSOCK` | the registration validation probe |
| `WSAPoll(NULL, 0, 10)` | -1, `WSAEINVAL` | never reached: `velo_scheduler_io_poll` returns early on `io_waiter_count == 0`, and the wakeup slot makes `nfds >= 1` otherwise |

## 2. Design

### 2.1 The Winsock arm of `ipc.c`

**Shape.** `#else /* _WIN32 */` becomes a full arm, a line-for-line mirror
of the POSIX one with this pivot table (all inside `ipc.c`; `ipc.h`'s
contract is unchanged, its "Windows: always -1" notes are deleted):

| POSIX | Windows | Note |
|---|---|---|
| `<sys/socket.h>` `<netinet/in.h>` `<arpa/inet.h>` `<netdb.h>` `<poll.h>` `<fcntl.h>` `<unistd.h>` `<sys/un.h>` | `<winsock2.h>` `<ws2tcpip.h>` (that order, before any `<windows.h>`) | `src/platform.h` is NOT the place (its own rule 2: no heavy OS abstraction there) |
| `int fd`, `-1` | `SOCKET`, `INVALID_SOCKET`, stored as `int` through `ipc_sock_to_fd()` / `ipc_fd_to_sock()` | DEC-129-1 |
| `close(fd)` | `closesocket(s)` | `velo_ipc_close` is the ONE close site today (socket.c, cgsock.h, main.c all call it) |
| `read`/`write` (`ssize_t`) | `recv`/`send` (`int`; `ssize_t` does not exist on MSVC) | `read()` on a SOCKET is undefined on Windows |
| `errno == EINTR` loops | dropped (Winsock is not signal-interrupted) | |
| `errno == EAGAIN \|\| EWOULDBLOCK` | `WSAGetLastError() == WSAEWOULDBLOCK` | `velo_ipc_write_once` only |
| `fcntl(F_GETFL/F_SETFL, O_NONBLOCK)` | `ioctlsocket(FIONBIO, &one/&zero)` | there is no "get": both setters set unconditionally; idempotent by construction |
| `shutdown(fd, SHUT_WR)` | `shutdown(s, SD_SEND)` | probed |
| `poll(&pfd,1,ms)` | `WSAPoll(&pfd,1,ms)` with `POLLRDNORM`/`POLLWRNORM`; ready mask `\| POLLHUP \| POLLERR` as today | `velo_ipc_poll_in`/`_out` |
| `setsockopt(SO_REUSEADDR)` | `setsockopt(SO_EXCLUSIVEADDRUSE)` | DEC-129-4 |
| `socklen_t`, `in6addr_any`, `getaddrinfo`/`freeaddrinfo`, `getsockname`, `htons`/`ntohs` | same names (`ws2tcpip.h`) | `setsockopt` takes `const char *` on Windows — cast at the 3 sites |
| AF_UNIX `listen`/`connect` (+`_rooted`) | stay `return -1` | DEC-129-5; `velo_ipc_local_port` keeps answering 0 for a non-TCP socket |

**Once-per-process Winsock init.** `velo_init` is the wrong hook: an
emitted program's driver (`tests/system/codegen_driver.c`,
`emit_export_boot`) deliberately does not call it, and `test_ipc` runs
with no engine at all. So: a file-static `ipc_winsock_ensure(void)` in
`ipc.c` (`InitOnceExecuteOnce` — `src/velo/core/sync.h` has no once
primitive, and this is the only Windows-only use), called at the top of
every socket-CREATING entry (`listen_tcp`, `connect_tcp`, `velo_ipc_pair`)
and from `velo_scheduler_io_init` (which needs the wakeup pair). As landed
(S1): the static `ipc_platform_init` in ipc.c's Winsock arm; io.c reaches it
only through `velo_ipc_pair`, so nothing is exported for it. No
`WSACleanup`: see DEC-129-2.

**`velo_ipc_pair(int out[2])` — new, both platforms.** POSIX:
`socketpair(AF_UNIX, SOCK_STREAM)`. Windows: the probed emulation (listen
on `127.0.0.1:0`, `getsockname`, connect, accept, close the listener; the
exact `socket.socketpair()` recipe CPython ships for Windows), plus
`SetHandleInformation(HANDLE_FLAG_INHERIT, 0)` on both ends. Both ends
blocking at creation; callers set what they need. It exists for two
reasons that must share one copy: io.c's Windows wakeup "pipe", and every
test fixture that today spells `socketpair(AF_UNIX, …)` or `pipe()` for an
io park (section 3). It is a runtime seam, not a test helper, because the
wakeup needs it first — "prefer an existing platform-abstracted seam over a
per-call `#ifdef`".

**Link line.** `target_link_libraries(velo_core PUBLIC ws2_32)` under
`if(WIN32)` in `src/CMakeLists.txt` (core owns ipc.c and io.c), and
`run_link_libs` in `main.c` prints `-lws2_32` on Windows for a program whose
reachable set binds anything in `ipc.h`/`io.h` (the existing runtime-row
table; the TLS row grows `-lws2_32 -lcrypt32` in S3). MSVC's
`#pragma comment(lib, "ws2_32")` is unnecessary when CMake carries it.

**Error mapping.** Nothing new reaches the language: every entry keeps its
`-1`/`0`/`1` contract and the natives keep minting the same five
`VELO_ERROR_SOCKET_*` codes. The ONE semantic the arm must preserve
precisely is `velo_ipc_write_once`'s "zero bytes, not an error" on
`WSAEWOULDBLOCK` (#306's timed `sock_write` loops on it). `WSAECONNRESET` /
`WSAECONNABORTED` / `WSAESHUTDOWN` on a `send` are plain `-1` (the POSIX
`EPIPE`/`ECONNRESET` are too); Windows has no `SIGPIPE`, so the
`ignore_broken_pipe` sites stay `!_WIN32` and the "write after peer close
is an IoError VALUE" pins become runnable there without them.

### 2.2 The IO backend: `WSAPoll`

**Why WSAPoll, not IOCP.** Velo's model is readiness-then-the-task-reads
(`docs/io-multiplexing.md`: "the wait reports readiness, it does not move
bytes"). IOCP is a COMPLETION model: the runtime would have to own a
buffer per outstanding read, issue overlapped `WSARecv`s before the task
asks, and hand bytes to the VM/emitted code on wake — a second engine
shape beside the POSIX one and a boxing-adjacent buffer-ownership question
for the C backend. `WSAPoll` is `poll(2)` with a different spelling and
two caveats, both measured (1.5) and both contained: the connect-failure
bug is unreachable while `connect` blocks, and the non-socket whole-call
failure is handled below. `select` (the pre-Vista fallback) caps at
`FD_SETSIZE`=64 per set and is rejected. IOCP stays the north star if a
Windows deployment ever needs >1k parked sockets per scheduler (WSAPoll is
O(n) per call, like `poll`) — that is a measured need, not a v1 one.

**Restructure io.c so the invariant has one copy.** Today the Windows
`#else` re-implements eight functions as stubs, including `io_cancel` and
`io_fini` — the cancel-set and teardown-finalizer members CLAUDE.md
requires to stay wired together. After S1 the file is: (a) the registry
(`io_waiters_reserve`, `io_register_waiter`, `velo__io_wait[_timeout]`,
`velo_scheduler_io_cancel`, `velo_scheduler_has_io`, the wake-and-compact
loop, `velo_scheduler_io_fini`'s release walk) with NO platform `#if`; (b)
one backend block with two arms behind four statics: `io_poll_native(fds,
n, timeout_ms)` (builds `struct pollfd` / `WSAPOLLFD` from the registry
and returns the ready count + fills a per-slot `hit` bool), `io_wakeup_
create(sched)` / `io_wakeup_close(sched)`, `io_wakeup_signal(sched)` /
`io_wakeup_drain(sched)`. The registry never sees a `pollfd`
(`velo_io_waiter_t` already stores raw `fd`/`events` for exactly this
reason, `types.h:1365`).

**The wakeup "pipe" on Windows.** `velo_ipc_pair` → both ends
`FIONBIO`; `wakeup_pipe[0]` is the end in the poll set (`POLLRDNORM`),
`wakeup_pipe[1]` the end `velo_scheduler_io_wakeup_signal` `send`s one byte
to (thread-safe: a 1-byte `send` on a connected stream socket is atomic
and a full buffer means a wakeup is already pending — the POSIX contract
verbatim). Drain is `recv` until `WSAEWOULDBLOCK`. The `int wakeup_pipe[2]`
field keeps its type under DEC-129-1. Creation failure degrades exactly as
on POSIX (bounded `VELO_CONFIG_IO_POLL_TIMEOUT_MS` instead of blocking).
Note the engine's Level-3 idle poll and its QSBR offline/online bracket,
the tick-1b non-blocking poll, `velo_scheduler_has_io` gating "not idle",
and every `wakeup_signal` call site (`scheduler.c` ×3, `future.c`,
`task_pipeline.c` ×2, `engine.c`) are already platform-neutral and become
live on Windows with no edit — that is the whole point of the split.

**Non-socket handles and the whole-call failure.** `velo__io_wait` on
Windows validates `fd` with `getsockopt(SO_TYPE)` and raises
`VELO_ERROR_INVALID_ARGUMENT` ("velo__io_wait: not a socket") on
`WSAENOTSOCK` — the same failure path a negative fd takes today (DEC-129-6).
Belt: when `WSAPoll` returns `SOCKET_ERROR` with `WSAENOTSOCK` (a socket
closed underneath a parked task, e.g. a `Socket` the program closed while
another task waits on it — legal today, the POSIX `POLLNVAL` wake covers
it), the backend walks `revents` for `POLLNVAL` and reports those slots as
hits, so the stale waiter is woken (its read then fails normally) instead
of the engine re-polling a dead set forever. The cancel set and finalizers
need no new member: an io park is still exactly one registry slot.

**The timed variant** (`velo__io_wait_timeout`, #193/#306) pairs the slot
with a timer; nothing in it is platform-specific.

### 2.3 Descriptors that are NOT sockets on Windows

What reaches `velo__io_wait` today, by caller: the VM and the C backend
pass socket fds only (every park site is a `Socket` or a TLS session over
one); `file.c`'s cooperative reader passes a file/FIFO fd on POSIX only —
its Windows arm is blocking CRT I/O and never parks (1.1); `shell_server.c`
passes AF_UNIX fds (POSIX only); tests pass `pipe()` ends (section 3). So on
Windows the registry only ever holds SOCKETs in practice, and 2.2's
registration check makes that a contract rather than luck. Consequences:
- `stdin`/pipes/files are NOT pollable by `WSAPoll` (they are CRT fds over
  file HANDLEs). The three stdin-readiness sites (`shell.c`,
  `debug_repl.c`, `debug_dap.c`) keep their own `poll()` + blocking
  fallback; `--dap` stays POSIX-only (DEC-D3-WINDOWS). A future cooperative
  pipe/stdin read on Windows is a different primitive (`PeekNamedPipe` /
  a reader thread) and is explicitly out of scope — filed as residue, not
  designed here.
- The `_open_osfhandle` trick (wrap a SOCKET in a CRT fd so `_read`/`_close`
  work) is rejected: `_close` would `CloseHandle` a socket (documented as
  wrong), the CRT fd table is capped, and `WSAPoll` needs the SOCKET back
  anyway. The int surface is a truncated SOCKET, never a CRT fd.
- `velo_ipc_local_port` on a CRT fd answers -1 (`WSAENOTSOCK`), the
  "closed or non-socket fd" case its doc already names.

### 2.4 TLS on Windows

**Options.** (A) OpenSSL cross-built for MinGW (`./Configure mingw64
--cross-compile-prefix=x86_64-w64-mingw32- no-shared --prefix=/usr/
x86_64-w64-mingw32`, now scripted: `tools/mingw_deps.sh` installs it and libffi into a user prefix), found by the existing
`find_package(OpenSSL)` once `if(NOT WIN32)` is lifted; (B) OpenSSL from
vcpkg on the maintainer's MSVC box (`vcpkg install openssl:x64-windows`),
the SAME `tls.c` arm; (C) an SChannel arm as a second `.c` behind `tls.h`
(the header was written library-neutral for this: "a Windows SChannel or
an mbedTLS arm (gitea #129) is a SECOND `.c` behind this same header").

**Recommendation: A + B now, C deferred (DEC-129-7).** One arm, one set of
step/direction semantics already pinned by `test_tls_shim` and
`tests/lang_cases/tls.velo`, exercisable under wine here before the
maintainer ever runs it. SChannel means re-implementing the resumable
handshake/read/write state machine over SSPI's `InitializeSecurityContext`/
`AcceptSecurityContext` loops with manual record buffering (~1k lines) and
a second place for the WANT_READ/WANT_WRITE direction rule to be wrong; its
one real advantage — the Windows trust store for free — is a 40-line
crypt32 shim under option A (S4).

**What `tls.c`'s Windows arm needs** (it compiles today only under
`VELO_LIB_HAVE_TLS`, so the ifdefs are local):
- `tls_set_nonblocking`/`tls_restore_flags`: `fcntl` → `ioctlsocket`. There
  is no "get the current mode" on Windows, so the saved-flags round trip
  cannot be literal. DEC-129-8: the Windows arm records `saved_flags = 0`
  (blocking) and restores BLOCKING at `conn_free`, relying on the documented
  invariant "every socket in this codebase is BLOCKING by default" (ipc.h,
  `sock_read`/`sock_write` docs); the one deliberate exception
  (`velo_ipc_set_nonblocking` inside a timed `sock_write`) restores before
  it returns and never overlaps a TLS session begin.
- `SSL_set_fd(ssl, int)` — OpenSSL's own API is `int` on Windows too and
  casts to `SOCKET` internally; the truncated-int surface matches it.
- `tls_capture_error`'s peer-close recognition: `errno == ECONNRESET/EPIPE`
  gains a `WSAGetLastError() == WSAECONNRESET/WSAECONNABORTED/WSAESHUTDOWN`
  twin (OpenSSL on Windows reports the Winsock code through
  `ERR_R_SYS_LIB` the same way).
- Link: `-lssl -lcrypto -lws2_32 -lcrypt32` (a static OpenSSL 3 on Windows
  pulls `crypt32` for its CAPI store and `ws2_32` for BIO sockets); the
  `--link-libs` row and `VELO_TLS_LINK` both grow accordingly.
- The VM path: `tls.velo`'s 13 `@extern` function rows need libffi for the
  target (MinGW: the recipe in docs/dev/windows-and-wine.md; MSVC: `vcpkg
  install libffi`) AND, on MSVC, a host export table the VM does not have (#3
  residue: `__declspec(dllexport)` on the ~13 host-`@extern` functions —
  `velo_tls_*` would join that list). The C backend emits direct calls and
  is unaffected. So under wine the TLS rows run once libffi+OpenSSL are
  cross-built; on MSVC only natively compiled TLS programs run until the
  export work lands (S5 names it; it is #3's slice, not this epic's).

**Trust store (DEC-129-9).** #160's `httpclient` requires an explicit `ca`
today and pass 2 adds a system-roots default. On Linux that is
`SSL_CTX_set_default_verify_paths` (OPENSSLDIR's `certs/`). On Windows
OPENSSLDIR is wherever the build said (`C:\Program Files\Common Files\SSL`
for vcpkg; nothing for a MinGW cross-build), so the default is empty: every
https request would fail `err_tls`. The right Windows default is the
system store: `CertOpenSystemStoreW(0, L"ROOT")` → `CertEnumCertificatesIn
Store` → `d2i_X509` → `X509_STORE_add_cert` into `SSL_CTX_get_cert_store`,
~40 lines in `tls.c`'s Windows arm behind a `velo_tls_client_ctx_new`
"system roots" mode (crypt32; the shape curl, Python's `ssl` and rustls-
native-certs use). `SSL_CERT_FILE` stays honoured as OpenSSL's own
override. This slice (S4) lands with or right after #160 pass 2's Linux
half and is why DEC-129-11 asks about ordering.

## 3. Test plan

### 3.1 Unit and integration gates that turn on (per slice)

| Binary | Today on Windows | After | Mechanism |
|---|---|---|---|
| `test_ipc` | 2/23 | S1: 17/23 (framing, pair-based send/recv/read/write, `listen_tcp(0)` round trip, `local_port`, `poll_in`, closed-peer write); the 6 `--file-root` AF_UNIX cases + `SIGPIPE` plumbing stay `!_WIN32` | `socketpair` → `velo_ipc_pair`; the `signal(SIGPIPE)` lines guarded, not the case |
| `test_io_multiplexing` | 1 IGNORE | S1: the whole file | its `socketpair` fixtures → `velo_ipc_pair`; the `TEST_IGNORE` arm deleted |
| `test_parked_task_teardown` (PARK_IO ×2), `test_pipeline` (UNWIND_PARK_IO), `test_timer_timeout` (×2) | guarded | S2: on | `pipe()`/`socketpair` → `velo_ipc_pair` (a pair nobody writes to is "never readable" exactly as a pipe is) |
| `test_lang_vm` socket group (11 rows) | guarded | S2: on (the `ValueError` rows move out of the guard regardless) | `velo_ipc` live; `socket_echo` is AF_UNIX → stays guarded or converts to TCP |
| `test_tls_shim` | dropped from the build | S3: built and run when `VELO_HAVE_TLS` | CMake `OR WIN32` lifted; `socketpair`+`poll` → `velo_ipc_pair`+`velo_ipc_poll_in/out` |
| `test_shell`, `test_shell_server`, `test_lang_codegen`, `test_module_dynamic` | dropped/compiled out | unchanged | fork/stdio/C-compiler/dlopen — not this epic |

Each conversion is a teeth-check target by construction: revert the
Windows arm in a `tools/teeth_run.sh` copy and the wine unit gate goes red
on the named binary (the `-t` target is `win_unit_tests` run by hand with
`VELO_WIN_BUILD=` pointing at the copy's `build-win`).

### 3.2 System runner

- S2 (as landed: the set became `NEEDS_AF_UNIX = {echo_server}`, one honest
  row; the old name is gone): `NEEDS_POSIX_SOCKETS` shrinks (the set and its
  skip branch are replaced, not emptied — "a test that nothing names is not coverage" cuts
  both ways: a dead skip-list is a trap for the next row). The 8 example
  rows then run in the `lang` shards under wine. `tcp_echo` is the
  end-to-end pin for S1 (expected `24`, today `0`).
- S2 (DEC-129-10): `http_hello` (host python client + curl against the
  wine listener) and `classifier_serve` (curl) are keyed on
  `TARGET_WINDOWS` today; re-key them on "can the host reach the binary's
  loopback" — true under wine, true on real Windows with curl/python on
  PATH, false only where the tools are missing (their existing
  skip-if-no-curl branches). `--check`-based rows stay off (no compiler).
- S3: `tls` and `link_libs` rows turn on when the cross build's CMakeCache
  says `VELO_HAVE_TLS=1` (the gate already reads it) — a Windows row's
  `--link-libs` expectation grows `-lws2_32 -lcrypt32`, and the
  `link_libs` group needs a `TARGET_WINDOWS` branch for that.
- The 4x `--host-wine` timeout scale covers the socket rows; the
  `win_system_tests` 1200 s ceiling has ~10x headroom (measured 79–352 s).

### 3.3 Loopback rules under wine

`docs/loopback-tests.md`'s two rules hold unchanged and need no Windows
spelling: `listen(0)` + `sock_port` ephemeral binds (probed: `getsockname`
answers on Windows) and the `Chan[int]` ready signal (platform-neutral).
Two facts specific to wine: (1) wine's sockets are the HOST's, so a
`velo.exe` listener is reachable from host-side python/curl on
`127.0.0.1` — the external-client rows work; (2) the 5 concurrent shards
each run their own `velo.exe` and `loopback_ports_unique` already keeps
the few remaining literal ports distinct across the corpus, so shards do
not collide. `SO_EXCLUSIVEADDRUSE` keeps that gate honest on real Windows
(with `SO_REUSEADDR` a port collision would SUCCEED there and one server
would silently take the other's clients — H1 of #137 all over again).

### 3.4 What only real Windows / MSVC can verify

- `SO_EXCLUSIVEADDRUSE` vs `SO_REUSEADDR` semantics (wine answered with
  the host's rule, 1.5).
- `WSAPoll` on a failed non-blocking connect (wine reports `POLLERR`; real
  Windows before 10 2004 reports nothing) — `connect` therefore parks a
  handshake in ticks and asks `select`'s except set (`velo_ipc_connect_finished`,
  velo/connect.h's WINDOWS note).
- `POLLHUP` composition on a peer close (MS documents `POLLHUP`; wine gave
  `POLLHUP` alone), and `WSAPoll` with a closed-underneath socket
  (`WSAENOTSOCK` whole-call failure — wine matched the docs).
- MSVC C-mode compile of the new arms: no `ssize_t`, `setsockopt`'s
  `const char *`, `InitOnceExecuteOnce`, `__declspec` for the VM's host
  externs (S5), the UCRT.
- The Windows Defender firewall prompt on the first non-loopback bind
  (`velo_ipc_listen_tcp` binds `in6addr_any`): a GUI session gets a dialog,
  a headless one is silently blocked for non-loopback peers; loopback
  tests are unaffected. Worth one line in `docs/lang/README.md`'s socket
  section after S1 lands; not a code change.
- The system ROOT store load (S4) and vcpkg OpenSSL/libffi (S3/S5).

## 4. Slices

| Slice | Content | Size / model | Pin |
|---|---|---|---|
| **S1** ipc + io arms | ipc.c Winsock arm per 2.1 (TCP; AF_UNIX refusal), `velo_ipc_pair` (+ internal Winsock start-up), io.c split per 2.2 + the WSAPoll/pair backend, `ws2_32` link + `--link-libs` row, `test_ipc`/`test_io_multiplexing` converted; `ipc.h`/`io.h`/`types.h` doc notes updated | L, **Opus** (the io.c split touches the cancel-set/finalizer invariant and the whole-call-failure arm; the ipc mirror is mechanical but every pivot row is a divergence opportunity) | `tcp_echo.velo` under wine answers `24`; `win_unit_tests` runs the two binaries' cases |
| **S2** test + runner sweep | `pipe()`/`socketpair` → `velo_ipc_pair` in the 3 park tests + `test_timer_timeout`; `test_lang_vm` socket group on; `NEEDS_POSIX_SOCKETS` deleted; `http_hello`/`classifier_serve` re-keyed (DEC-129-10); `docs/io-multiplexing.md`, `docs/dev/windows-and-wine.md` ("only the SOCKETS are POSIX-only" paragraph), `tests/system/run_tests.py` comments rewritten | M, Sonnet | `win_system_tests` runs 7 of the 8 rows (echo_server is AF_UNIX); each conversion teeth-checked by reverting S1's arm in a copy |
| **S3** TLS on Windows | OpenSSL cross-build recipe in docs/dev/windows-and-wine.md (+ libffi applied on the box); CMake lifts `if(NOT WIN32)`; `tls.c` Windows arm per 2.4 (ioctlsocket, DEC-129-8 mode shadow, WSA peer-close twin); `test_tls_shim` built on WIN32 over `velo_ipc_pair`; link rows grow `-lws2_32 -lcrypt32`; wine `tls`/`link_libs` rows on | L, **Opus** (direction rule + error recognition are the two load-bearing TLS invariants; both have pins that must stay red when neutered) | `tls_echo.velo` under wine; `tls_round_trip` system row; `test_tls_shim.exe` green. Also: edit CLAUDE.md's "TLS awaits #129 S3" when S3 lands |
| **S4** Windows trust store | the crypt32 ROOT-store loader behind the client context's system-roots mode (DEC-129-9); joins #160 pass 2's "system-root default" | S, Sonnet | an `https://` fetch with `ca=""` verifies against the store on a real Windows box; under wine, wine's own (empty/minimal) ROOT store makes this a maintainer-only check — pin the LOADER (a cert planted via `certutil`/wine's store) not a public fetch |
| **S5** MSVC pass | with the maintainer: vcpkg OpenSSL + libffi, MSVC compile fixes, the 3.4 probes on real Windows (run the S1 probe shape as a unit case), `__declspec(dllexport)` on the host-`@extern` set (landed as a generated `.def` instead) so `tls.velo` reaches the VM there (#3's residue, cited not redone) | S–M, Sonnet (needs the user's box; cannot run here) | the maintainer's `ctest` + the probe case's printed table |

Not this epic (filed as residue when S2 lands): IOCP backend; AF_UNIX via
`afunix.h`; cooperative stdin/pipe reads on Windows; `--dap` on Windows;
SChannel arm; a non-blocking connect with deadline (needs `select`/
`ConnectEx`, not `WSAPoll`, per 1.5).

## 5. Decisions for the user

- **DEC-129-1 — the fd surface.** (a) keep `int` everywhere and store a
  `SOCKET` truncated through one helper that refuses a handle `> INT_MAX`
  (closes it, returns -1); (b) a per-process handle table mapping small
  ints to SOCKETs; (c) widen the surface to `intptr_t`/a `velo_fd_t`
  typedef through `velo_io_waiter_t`, `velo_lang_socket`, `velo_tls_conn`,
  the VM's `io_fd`, `wakeup_pipe[]` and every emitted `int` fd in
  `codegen_async.c`/`cgsock.h`/`cgtls.h`. **Recommend (a)**: it is
  OpenSSL's own convention (`SSL_set_fd(int)`), CPython's (`fileno()` is an
  int on Windows), handle values are small multiples of 4 in practice
  (measured 56/64), and the guard makes the one theoretical failure loud.
  (b) adds a lock and a lookup to every call for no observable gain; (c)
  touches both backends' emitters for a representation detail — the
  "representation is not semantics" lesson says no.
- **DEC-129-2 — WSAStartup lifetime.** (a) lazy once from the socket-
  creating entries + `velo_scheduler_io_init`, never `WSACleanup` (the
  process exit reclaims; libuv and Go do exactly this); (b) `WSAStartup` in
  `velo_init` + `WSACleanup` in `velo_shutdown`; (c) both: lazy init, and a
  flag-guarded cleanup in `velo_shutdown`. **Recommend (a)**: (b) misses
  emitted programs and engine-less callers (`test_ipc`); (c)'s cleanup must be
  proven to run after every pool-freeing path in every driver (`main.c`
  frees the VM's pools before its `velo_shutdown` at line 2721, but the
  emitted driver and the test suites each have their own order), because
  `WSACleanup` resets sockets still open underneath their owners. If the
  user wants symmetry, (c) with the cleanup moved to a process-exit
  `atexit` is the safe spelling.
- **DEC-129-3 — IO backend.** `WSAPoll` (recommend, 2.2) vs IOCP vs
  `select`. Choosing IOCP is a different epic (completion model).
- **DEC-129-4 — port reuse.** On Windows set `SO_EXCLUSIVEADDRUSE`, never
  `SO_REUSEADDR` (recommend) vs mirror the POSIX line literally. The POSIX
  motivation (rebind through TIME_WAIT) does not exist on Windows; the
  literal mirror enables port hijacking and defeats `loopback_ports_unique`
  on a real Windows box.
- **DEC-129-5 — AF_UNIX on Windows.** Keep `listen(path)`/`connect(path)`
  a refusal (`IoError`, as today) (recommend) vs an `afunix.h` arm
  (Windows 10 1803+; wine support is partial and unmeasured; the only
  in-tree AF_UNIX user is the fork-based `--shell`, POSIX anyway).
- **DEC-129-6 — non-socket handles.** Refuse at registration with
  `VELO_ERROR_INVALID_ARGUMENT` (recommend) vs let `WSAPoll` answer
  `POLLNVAL` and wake the task to a blocking read. The belt for a socket
  closed under a parked task (POLLNVAL sweep on `WSAENOTSOCK`) is built
  either way.
- **DEC-129-7 — TLS backend on Windows.** OpenSSL behind the shim on MinGW
  (cross-build) + MSVC (vcpkg) (recommend) vs SChannel now vs OpenSSL on
  MinGW only (leaving MSVC TLS-less). Recorded 2026-09-12: "OpenSSL on
  POSIX first; Windows arms later behind the same shim" — this is that.
- **DEC-129-8 — the shim's fd-mode shadow.** Windows cannot read a socket's
  blocking mode: (a) assume-blocking at session begin and restore BLOCKING
  at free, per the documented invariant (recommend; one `#ifdef` inside
  `tls_set_nonblocking`/`tls_restore_flags`); (b) carry a `nonblocking` bit
  in `velo_lang_socket` maintained by `velo_ipc_set_[non]blocking` and
  change the shim's begin calls to take the struct — a wider API change
  that also forces the shim to know the language's socket type.
- **DEC-129-9 — Windows trust store.** Load the system `ROOT` store into
  OpenSSL for the system-roots default (recommend) vs require an explicit
  `ca` / `SSL_CERT_FILE` on Windows forever (the #160 default would then
  be POSIX-only — a documented divergence the FIX-don't-go-around rule
  argues against).
- **DEC-129-10 — which wine rows turn on.** Re-key `http_hello` and
  `classifier_serve` on host-tool availability so they RUN under wine
  (recommend) vs leave every external-client row `TARGET_WINDOWS`-skipped
  until the maintainer's box runs them. The gate's shards and timeout
  scale already absorb them.
- **DEC-129-11 — ordering vs #160 pass 2 and the 0.1.2 triage.** Run
  S1–S3 as queued (0.1.2 per the 2026-10-09 triage); S4 lands together with
  #160 pass 2's Linux system-roots default or immediately after it
  (recommend), vs S4 first as a standalone shim mode nothing calls yet.

## 6. Residue found by this round (not this epic)

- `tcp_echo.velo` and `http_hello.velo` answering `0` on Windows is a
  silent-wrong-answer class the runner only hides; after S2 there is no
  Windows skip left to hide behind. If any future platform stub returns a
  handleable `IoError` for "unsupported", prefer a FAULT with a message
  naming the platform — a decline is safe, a wrong value is not.
- The libffi-for-MinGW recipe in docs/dev/windows-and-wine.md is not
  applied on this box; the `win_system_tests` gate therefore silently
  skips every FFI row (`--have-ffi=0`). Box setup, but worth a line in the
  release checklist.
- `src/velo/core/sync.h` has no once primitive; if a second lazy-init
  appears, lift `ipc_winsock_ensure`'s shape into it.
