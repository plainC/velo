<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
**`sock_fd` IS GONE (gitea #127).** C15 shipped a `sock_fd(s) -> int` accessor
so a C shim could act on a connection velo accepted. The ruling is that **the
`Socket`'s fd stays hidden**, and C16 retired it: the operations that need a
descriptor read it inside C (the `tls` module's parking builtins take the
`Socket` itself), and `sock_fd(s)` is now an unknown name. Opening the fd again
later would be an additive change; hiding it after exposing it would not have
been.

**Moving a handle into a spawned task (gitea #110).** A `Socket`/`File` value
passed as a `spawn` argument is **MOVED**, not shared: ownership transfers to
the child (its pool-array slot moves into the child's own pool on BOTH
backends — for `File` on the VM since gitea #246; the child's teardown
therefore closes a handle it never closed itself, plain return or contained
fault alike), and the parent's own binding is **dead** after the spawn statement
— reading or passing it again (including a second time in the SAME spawn
call, `spawn f(conn, conn) inside d`) is a checker error naming the variable
and the spawn's line, on both backends. A **rebinding** (`conn = accept(s)!`
on the next iteration) revives the name — but **only at the same block-
nesting level as the move**: a rebind reachable on only ONE of two
mutually-exclusive paths (one arm of an `if`/`elif`/`else`, one `match` arm,
a `while`/`for` body relative to code after the loop, since the loop might
run zero times) does **not** revive the name for code after that construct
closes — the checker's branch-merge (the same mechanism that POISONS a name
two arms leave at different types) keeps it moved unless **every** arm
rebinds it. Only a reassignment at the same nesting level as the move, or
one every mutually-exclusive arm performs, clears it. A `defer:`/`errdefer:`
body is checked TWICE: once at its own lexical position (catching a defer
written AFTER the move), and again at its enclosing block's exit against
the moved state of EVERY exit that leaves the block after the defer is
declared — the fall-through, and each `return`, `break`/`continue` past it,
`fail` and propagating `!` (an `errdefer`: the error exits and the
fall-through, not a `return` or a jump) — catching the opposite ordering: a defer written BEFORE a LATER
`spawn` that moves the name it reads, since the defer body actually RUNS at
the exit, after that move. A move followed by an early `return` is refused
even when the fall-through rebinds the name (gitea #758). **A park is an
exit too** (gitea #799): a task cancelled while it is parked runs every
`defer` and `errdefer` still armed there (below, "A cancelled task runs its
cleanup"), so a move followed by ANY park before the rebind — a `time.sleep`,
`await`, `select`, `recv`, a bounded `send`, a socket/TLS wait, a call that
can wait, a coop yield, a `for` over a channel, file I/O (a park on the VM;
one checker for both backends), or the Domain's own join — is refused the
same way, naming the park: rebind the name before it (inside the `with
Domain()` block, right after the `spawn`), or let the child close what it
was given.
This is why the exclusion is a MOVE, not a wider share: the C backend gives
every task — the entry task and
every spawned child alike — its OWN pool of open handles, closed at that
task's own terminate, so two tasks each believing they own the same fd would
double-close/double-free it at their two different teardowns; moving the
handle's pool-array slot from the parent's pool to the child's at the spawn
statement (`velo_lang_socket_pool_move` / `velo_lang_file_pool_move`,
`velo/lang/socket.h` / `velo/lang/file.h`) keeps exactly one pool responsible
for it. The bytecode VM gives each spawned child its own pools too, so the
SAME `velo_lang_*_pool_move` runs there at `spawn` (Socket since gitea #134,
File since #246); the checker's move rule is what keeps the two backends
agreeing about which programs are legal, and the pool move is what makes a
child's teardown the one close on both.

**Moving a Socket OUT as a result (gitea #238).** The reverse direction
moves too: a parking task may return a `Socket` — plainly (`-> Socket`) or
as the ok half of a fallible result (`-> Socket ! IoError`, the
connect-with-retry shape) — to a sync caller or to a spawn's `await`, on
both backends. The finishing task's pool hands the handle to a holder the
result's future owns, and the reader takes it into its own pool, so exactly
one pool closes it: the reader's at its teardown, or — when nobody reads
the result (never awaited, a cancelled owner) — the future's release. A
handle the callee did not own (a sync call's borrowed argument, returned)
crosses unchanged. A `select` capture of such a future, and a `File`
result, still decline natively. A `TlsConn` crosses as the raw pointer: it
has no pool of its own, so a result that can hold one takes the callee's
sessions and the Sockets they ride with it.

**The moved argument must be a PLAIN VARIABLE (gitea #262).** Both backends'
move is keyed on the spawned PARAMETER's static type alone, with no regard
for what kind of expression the argument was — so a struct field
(`spawn handle(s.conn) inside d`), a list/dict element
(`spawn handle(xs[0]) inside d`), or a call result
(`spawn handle(pick(s)) inside d`) is refused by name, *"a Socket/File spawn
argument must be a plain variable — bind it to a local first"*. A field or an
index is refused because it aliases the container it was read from — `s.conn`
is still reachable through `s`, `xs[0]` through `xs`, after the spawn has
moved the handle out from under it. A call result is refused for the same
reason even though it LOOKS safe: a genuinely fresh handle (`accept(l)`,
`open(path)!`) would be, but the checker cannot tell that apart from a getter
that simply hands back a handle still reachable elsewhere — `task pick(h:
Holder) -> Socket: return h.conn` returns the SAME object `h.conn` still
names, so admitting call results would let `spawn handle(pick(h)) inside d`
move it out from under `h` exactly as the field-read shape does.

**…and the variable must OWN its handle (gitea #473).** Binding the same
expression to a local first does not change what it aliases: `c = pick(h);
spawn handle(c) inside d` (or `x = ident(s)`, `x = xs[0]`, `x = box.conn`)
would still move a handle another name reaches — natively that segfaulted.
So a Socket/File spawn argument must be a variable the checker can see owns
its handle: a task/method PARAMETER (it was moved or lent in), or a local
bound straight from a builtin that mints one — `c = accept(l)!`,
`c: Socket = connect(h, p) !`, the `case c:` capture of `match connect(…)` or
`match accept(…)`,
`f = open(path) !`, `g = stdin()` (an allow-list: a container method such
as `d.get(k, s)` or `xs.pop()` hands back an existing element and does not
qualify) — or from a velo task, plain or `module.task()`, whose parameters
are all ints, floats, bools, strs, chars or enums: no handle can flow into
it, so the one it returns was minted inside it and moved out. One handle-
carrying, container, struct or generic parameter disqualifies the task, and
so does a method or a function value.
Anything else is refused, *"'c' may share its Socket with another name, so
a spawn cannot move it"*; a name owning on only one branch of an
`if`/`match` does not own it past the join, and a loop body is re-checked
under its own back-edge, so a second iteration cannot move a name the first
already moved or re-bound to an alias. **The rule applies to
a KEYWORD-spelled argument exactly as it does to a positional one** —
`spawn handle(conn=s.conn) inside d` is refused by the same name, and
`spawn handle(conn=s) inside d` moves `s` and marks it moved just as
`spawn handle(s) inside d` does — the checker resolves every argument to
the DECLARED parameter it fills (whichever spelling supplied it, and
whatever order a call writes its keywords in) before asking whether that
parameter is a Socket/File. `sync-call-to-async` (a plain call to an async task,
lowered as an implicit spawn+immediate-await in the same statement) admits a
Socket/File argument as a **BORROW** (gitea #284, superseding the earlier
blanket refusal): the caller is suspended until the callee returns, so
sharing the raw handle is sound — the hidden spawn stores a copy of the
pointer in the child's parameter field but never enters it into the child's
own pool, so the child's own teardown cannot touch it, and the caller keeps
using (and eventually closes) the same handle exactly as the VM's shared
frame always let it. One shape is a COMPILE ERROR on both backends (gitea

**A Socket FIELD is LENT inside a joined Domain (gitea #1573, DEC-1573-1
(b)).** `spawn drain(p.stdout) inside d`, within `with Domain() as d`,
neither moves nor copies the Socket: it stays in the spawner's pool and the
child shares it until the block's join, which every exit edge of the block
runs. That is how a command's stdout and stderr drain in two tasks at once:

```python
p = subprocess.start(["make"]) !
with Domain() as d:
    out = spawn drain(p.stdout) inside d
    err = spawn drain(p.stderr) inside d
status: subprocess.Exit = subprocess.wait(p) !
```

The checker admits the field only when `p` is a local or parameter bound
before the `with`, owning its Sockets (as a moved variable must, above), no
other name reaches `p` or the field, the spawn is in no loop inside the
block or in a comprehension (a second pass would lend it again), `p` and
the field are passed elsewhere only to calls that keep nothing (a builtin,
or a task returning a word, a string, or a struct or sum that can hold no
handle, as `subprocess.wait`'s `Exit`), a parameter `p` has no sibling
parameter that could hold the same Socket, and the spawned task does not
move the parameter on. Until the block ends, `p` may be used only to read a
field it does not lend (`close(p.stdin)` is fine; `p.stdout`, `p` whole and a
second lend of the same field are refused). A borrowing child is PINNED to
its spawner's scheduler (`--why-pinned` says `arg-borrow`), so the tasks
sharing a Socket take turns on one thread. After the block `p` is ordinary
again: a stream the child closed is closed for the owner too (`close` is a
no-op, a read faults as on any closed Socket), one the child did not close
reads on from where the child stopped, and `subprocess.wait(p)` works either
way. A child that faults or is cancelled while it holds the field leaves it
open, in its owner's pool. Only a Socket field is lent; a File field is
still refused. A `defer` or `errdefer` in the Domain block that names `p`
refuses the lend, since it runs before the join. A lend is refused when the task that produced `p` (a `let`, an
assignment or a match capture), or a task it reaches by calls, may store one
Socket local into two holders (`Pair(a=s, b=s)`, or one Socket given to two
setters of a `mut` struct): two fields could be one stream. The scan ignores
control flow, so a Socket stored once in each branch of an `if` is refused
too. The construction itself stays legal. Not traced, so still accepted: a
parameter `p` (its callers may build the aliasing struct) (gitea #1688).

### Per-task streams and pipes

A task owns three stream slots, and a child inherits them at its `spawn`. A slot
set later does not reach a child already spawned, and a child's change never
reaches its parent or a sibling.

| Builtin | Meaning |
|---|---|
| `stdin()`, `stdout()`, `stderr()` | A `File` over the slot. |
| `set_stdin(f)`, `set_stdout(f)`, `set_stderr(f)` | Point the slot at `f`, which must be open in that direction. The slot keeps its own descriptor, so `f` can be closed. A `File` from `stdout()` or `stderr()` restores what it was taken from. A slot belongs to the task, so one set in a called task stays set after it returns; a spawned task's stays its own. |
| `pipe()` | The reading end of a new pipe, a `File`. |
| `pipe_writer(r)` | The writing end of the pipe `r` reads, once. |

`print` goes to the stdout slot. `set_stderr(stdout())` is the shell's `2>&1`, and
the order of redirects means what it means in a shell. A slot left alone is the
process's stream.

```python
task yes() -> int:
    """Writes for ever."""
    while True:
        print("y")
    return 0

task main() -> int:
    """yes | head -3."""
    r = pipe()
    w = pipe_writer(r)
    out = stdout()
    with Domain() as d:
        set_stdout(w)
        a = spawn yes() inside d
        set_stdout(out)
        close(w)
        print(readline(r), end="")
        close(r)
    return 0
```

**A full pipe stops the writer, not the scheduler.** The bound is the kernel's
pipe buffer, or on Windows, where a pipe is a loopback socket, its buffers. The
writer's task parks, and so does a reader of an empty pipe. EOF
reaches the reader when the last task holding a writing end exits or closes it.

**A write to a pipe whose reader has gone ends the writer**, as a cancellation
at that statement does: its defers run and the Domain does not fault; `await` of
it reports a cancelled child. When the writer is `main`, the program exits 141,
what a shell shows for SIGPIPE, with nothing on stderr. So does a `print` to a
closed process stdout: `velo prog.velo | head` ends quietly, on both backends. In
a program whose reachable code never calls `pipe()` a `print` is no park, so a
task that meets a gone reader there faults; that fault, in `main` or joined from
a child, is the same quiet 141, with defers run, unless another child faulted for
a real reason. In a program that calls `pipe()` such a child is a cancelled child,
as above. So a reachable `pipe()` anywhere in a program changes what a worker's
broken pipe does: without one it ends the program, as SIGPIPE would, and with
one it ends only that worker.

**Reading standard input beside a `spawn` turns the same latch on.** A program
whose reachable code reads standard input and also holds a `spawn` is latched as
if it named `pipe()`, so a task waiting for a slow stdin leaves its scheduler to
the other tasks instead of waiting in place. A read is `input()`, `read`,
`readline` or `lines` of `stdin()`, or a `for` over it, where `stdin()` is the
call itself or a name the same task binds to it (`f = stdin()`). A program that
reads stdin and spawns nothing keeps the plain read. Not followed: a stdin File
handed to another task or function as an argument, kept in a struct field or
bound by `with ... as f`, and a comprehension over stdin; a read there waits in
place. On Windows a console or CRT stdin cannot park, so
its read waits in place there too.

In a latched program every `print`, `write` and File read can park, on both
backends. A program that is not keeps its plain `print`. Two
consequences of a latched program:

- Code that cannot park cannot wait. A generator body or a dunder that meets a
  full pipe faults on the VM, and such a program does not lower natively. A
  `print` in a `defer` body does not lower natively either.
- Natively a File read parks bound whole, `x = readline(f)` or
  `x = readline(stdin())`, or at the head of `for line in f` or
  `for line in stdin()`. Any other read, `print(readline(f))` or
  `return readline(f)`, runs on the VM, as does a comprehension over a File.

**A regular file parks too, at its park sites.** A disk read or write never
says "not ready", so it cannot wait for readiness: a program that can run
another task while one waits (it reaches a `spawn`, a `with Domain()`, a
`parallel` loop or `pipe()`) hands the call to a small pool of helper
threads and parks until it is done, so a slow disk stalls only the task
that asked. A read the page cache already holds runs in place on Linux. That
happens at a FILE PARK SITE: `x = read(f)`, `readline(f)`, `read(f, n)` or
`lines(f)` (or the bare call) with `f` a plain name, the same read inside
a statement's expression when it is the expression's only read and every
other operand on its way is a literal or a name (`print("got",
readline(f).strip())`, `if readline(f) == "\n":`, a `while` condition,
`for x in lines(f)`, a `match` subject; not after `and`/`or`, in a ternary
arm, nor as a whole `return`, `if` or `match` head), `write(f, s)` or
`print(..., file=f)` (with no `flush=`) as a statement, `for line in f`,
and `f = open(p, "w")` (with or without `!`, its mode and `perm=` literals;
a computed one opens in place), in a task that already waits for something or is only
ever spawned: in its body, in `if`/`while`/`for` blocks, `with <file>`
bodies, a loop's `else`, an unpacking and `match` arms, never in `defer`, `select`, `with Domain()`,
lambda or generator bodies. Every other File operation, and every one in a
program with no `spawn`, runs in place as before; such a program never
starts a helper. A plain `print`, even to a `set_stdout`-redirected file,
keeps the `pipe()` rule above. A task cancelled while its call
runs on a helper does not wait for it: the read is dropped, and a write may
still land, as may an `open` that creates its file (the descriptor it opened
is closed). An operation on the same File after that (in a `defer`, say)
first waits in place for the call to finish, so it sees the File as the
call left it. A cancelled `open` is not ordered before what follows: a
`"w"` open may truncate the file after the task's defer or a later open of
the same path has written it. `fs.read_at` (`fs.write_at`, `fs.stat`, `fs.stat_file`, `fs.list_dir`, the mutations `make_dir`, `remove_dir`, `remove_file`, `rename` and `copy_file`, and `read_file`, `write_file` and `append_file`, `sync` and `close_checked`, and `walk`, `glob` and `remove_tree` alike) parks the same way when every call of it
in the program is made by a task that already waits for something or is
only ever spawned, as a statement that binds, discards or matches it;
otherwise every call of it runs in place. The helpers start at the first such call, at most
`min(8, max(2, CPUs))`, or `VELO_FILE_HELPERS` (a whole number from 1 to 64).
`VELO_FILE_NOWAIT=0` turns the in-place cached read off, so every read at a
site goes to a helper (for a file system that answers that check wrongly).
The design is `docs/file-api-design.md` section 7.1.

Close the pipe ends a task no longer uses, and always one moved into a spawn:
a `File` stays with the pool that minted it on the VM. Slots close at task exit
on both backends. A runtime
fault's line goes to the process's stderr, not the slot. The design is
`docs/task-stdio-design.md`.
#480, #841): a task that moves its own Socket/File parameter into a further
**ordinary** `spawn` cannot be called without `spawn` -- the spawn's move
logic (`velo_lang_socket_pool_move`/`_file_pool_move`) searches the spawning
task's OWN pool for the handle, but a borrowed handle was never entered there
(its true owner is the caller), and on the VM the move takes the handle out
from under the caller. `spawn` such a task instead (the handle then moves by
design). A call through a function value is judged by the task names its
local is bound to; a Socket/File given to a function value of unknown origin
(parameter, field, list element, lambda) is refused too
(`sync_call_moving_param_via_function_value_rejected`,
`sync_call_via_function_value_param_rejected`; the accepted twin is
`sync_call_using_param_via_function_value_ok`). Refused by `tc_check_sync_handle_moves` (typecheck_handlemove.c)
with `node_spawns_with_bare_name` (codegen_classify.c) kept as the native
belt; see `sync_call_moving_socket_param_rejected`
(`tests/lang_cases/typecheck/`) for the pinned shape, and
`native_sync_call_socket_arg_used_after_call` /
`native_sync_call_file_arg_used_after_call` for the ordinary borrow (the
caller using the handle again right after the sync call returns). See
`native_socket_move_accept_loop` / `native_file_move_spawn_writer`
(`tests/lang_cases/codegen/`) for the unrelated plain-`spawn` MOVE shape
this enables: an accept loop that spawns a per-connection handler task and
hands it the accepted socket directly, which the handler's own teardown then
closes.

**The `http` standard-library module (gitea #55 S3/S4)** parses an HTTP/1.1
request off a raw byte stream in pure velo, no `@extern`:
`import http; req: http.Request = http.parse_request(raw)!` (or `match` it
to catch `http.HttpError` and `http.Incomplete`). `Request` carries `method`/`path`/`version`/
`headers: List[http.Header]` (a `Header{name, value}` list — NOT a `Dict`,
so a repeated header name and the wire ORDER both survive) /`body`, and
`http.header_get(req, name)` is the case-insensitive convenience lookup
(`""` when absent, the same "not found" split `json`'s `obj_get` uses).
`http.parse_query(s) -> Dict[str, str]` reads a URL query or a urlencoded
form body (`req.body`): one leading `?` is dropped, `+` is a space, the first
occurrence of a key wins, a pair without `=` has the value `""`, and
`http.parse_query_all(s) -> Dict[str, List[str]]` keeps every value in order;
`http.query_of(req)` parses the query of `req.path`. `http.url_decode(s)` is
the strict percent-decoder (a `+` stays) and `http.url_encode(s)` escapes all
but `A-Z a-z 0-9 - . _ ~`. Nothing here fails: a malformed escape stays as
written, and text whose decoded bytes are not valid UTF-8 comes back unchanged.
`parse_request(raw) -> Request ! HttpError | Incomplete`: an
`HttpError{msg, status, pos}` is a request that can never parse, `status`
the HTTP status to answer (400 malformed; 431 oversize header block, 414
oversize request-target, 413 oversize body — gitea #308; 505 a
well-formed-but-unsupported HTTP version) and `pos` the byte offset where
the problem was found; an `Incomplete{msg}` is "not a complete request
yet", `msg` saying what is missing (gitea #1133, DEC-1133-9) —
`read_request(s: Socket, read_timeout: int =
http.default_read_timeout_ms) -> Request ! HttpError` is the accumulation
loop over `sock_read` that reads on at `Incomplete`,
enforcing `max_header_bytes`/`max_request_target_bytes`/`max_body_bytes`
(8192/2048/1MiB by default) along the way. `parse_request` is a plain, non-parking task and lowers natively
with no restriction (see `examples/http_parse.velo`); `read_request` DOES
park, and — CLOSED, gitea #107 (the struct-ok-half crossing) and #110 (the
Socket-argument move rule) — both its `Request ! HttpError` result AND its
`s: Socket` parameter now cross a spawn/await boundary natively too
(`native_http_read_request_loopback`). This is what the accept-loop SERVER
DRIVER (gitea #55 S5, `http.serve`/`http.Handler`, below) is built on.
`read_timeout` (gitea #193, closing gap G6/G9) is `sock_read`'s own
`timeout=` keyword threaded through: each individual read gives up after
this many ms, so a peer that opens the connection and sends nothing no
longer pins this call forever — the loop reports that as `HttpError(...,
408)` (`code == 1504`, `VELO_ERROR_SOCKET_READ_TIMEOUT`, the same reserved
code this file's raw-socket section names) rather than the generic 500 an
ordinary read failure gets. `default_read_timeout_ms` is 30s. A SPAWNED
call used to have to name `read_timeout` explicitly (the arity finding
`http.serve`'s own docstring records in full: a spawn's native lowering
required every parameter of its callee present in the call's own AST,
default or not); gitea #251 fixed the root cause, so a spawn may now omit
a trailing default exactly as a plain sync call always could.

**The response writer (gitea #55 S4)** is the same module's other half:
`http.response(status, body) -> http.Response` (`Content-Type:
text/plain; charset=utf-8`), `http.response_json(status, body)`
(`application/json`), `http.response_html(status, body)` (`text/html;
charset=utf-8`, for a page from the `html` module), and
`http.response_error(status)` (a short
plain-text body naming the status, e.g. "404 Not Found") are the one-line
constructors for the common cases; `http.response_set_header(mut r, name,
value)` replaces an existing header by lowercased name (order preserved)
or appends a new one. `http.serialize_response(r, keep_alive: bool =
False) -> str` renders the exact wire bytes — the status line, `r`'s own
headers in order (names render exactly as stored, lowercased, never
re-cased to Title-Case: HTTP header names are case-insensitive by spec),
then this function's OWN `Content-Length` and a `Connection` header —
`keep-alive` when `keep_alive`, `close` otherwise, always one or the
other (gitea #195, superseding DEC-HTTP-5's unconditional `close`; see
the KEEP-ALIVE paragraph below) — dropping any caller-set entry of
either first, so they are REPLACED, never duplicated. A plain sync task,
so the default costs nothing at any call site.
`http.write_response(s: Socket, r: Response, write_timeout: int | None =
http.default_write_timeout_ms) -> int ! IoError` is the `sock_write` (S1;
its own `timeout=` keyword, gitea #306, see this file's raw-socket
section) pairing of `read_request`, still `Connection: close` always (its
own `keep_alive` stays at the default): unlike `read_request`, its result
crosses a spawn/await boundary with NO restriction, since its OK half is
a plain `int` (`sock_write` DOES now park internally, but that is purely
this task's own body, invisible at its result boundary). `http.reason_
phrase(status: int) -> str` answers the v1 set's phrase
(200/201/204/400/404/405/413/414/417/431/500/501/505 — all RFC 9110
except 431, which is RFC 6585 section 5) or a generic
"Unknown Status" for any other IN-RANGE value — never a fault; a `status`
outside 100-599 altogether is not a real HTTP status at all and FAULTS
(a programming error, not a rare-but-legal input), checked in both
`reason_phrase` and `serialize_response` itself so a `Response` built by
hand cannot skip it. A header NAME or VALUE containing a raw CR/LF (response
splitting), or a NAME containing `:`/whitespace, is likewise a programming
error and FAULTS, checked in both `response_set_header` and
`serialize_response` so neither the ordinary path nor a hand-built `Header`
can pass injected framing through onto the wire. See
`examples/http_response.velo`.

**The server driver (gitea #55 S5)** ties the two halves together:
`http.serve(port: int, h: Handler, max_conns: int = 0, read_timeout: int =
default_read_timeout_ms, ..., accept_loops: int = 1, host: str = "",
max_open: int = ...) -> int ! IoError` listens, then accepts
connections forever (`max_conns == 0`, the default)
or up to `max_conns` of them, at most `max_open` OPEN at once (default half
of `os.fd_limit()`, 16..10000; `0` unbounded; at the cap the listen backlog
holds new clients, docs/dos-census.md row S2), each request's head and
body due within `request_timeout` (30 s) and an idle kept-alive connection
closed after `idle_timeout` (20 s, at most `read_timeout`; rows H2, H3),
spawning one private handler task per
connection under a single `Domain` for the server's whole lifetime — the
same "one long-lived `Domain`, a `while` accept loop, a bare `spawn` per
connection" shape as `native_socket_move_accept_loop`, except that
`Domain` is CONTAINED (`isolate=True`, gitea #134 CF-S3): one handler's
fault is logged and its own connection reclaimed, but never cancels any
other in-flight connection or `serve` itself (see
`docs/contained-fault-design.md`). `Handler` is a
`protocol` with one method, `handle(self, req: Request) -> Response` —
**not** a bare function value: a `(Request) -> Response` VALUE cannot
cross the per-connection `spawn` natively (`native_expr_ok`'s func-call arm
admits only a one-`int`-argument call, backlog #76 residue, and
`native_spawn_ok`'s argument fence has no func-value disjunct at all),
while a protocol value already crosses a spawn boundary by an existing,
proven mechanism (`velo_cgproto_copy`; see `protocol_spawn_arg_deep_copy`
in `tests/lang_cases/codegen/`). Application state a handler needs (a
served model, a counter, a config value) lives in the FIELDS of the struct
implementing `Handler`, riding along as an ordinary part of that
boundary-copyable value. Each connection's handler accumulates and parses
a request, calls `h.handle`, writes the reply, and — PERSISTENT
connections since gitea #195, see the KEEP-ALIVE paragraph below — either
reads the next request off the SAME socket or `close`s it; a real parse
failure answers `response_error(status)` and closes unconditionally
instead of running the handler at all. The listener is `close`d whenever the
accept loop exits (`max_conns` reached, or a `Domain` deadline/cancel
reaching the parked `accept` — no new cancellation mechanism, the
runtime's ordinary per-task registration cancel set already covers it),
and `serve` itself does not return until every spawned handler has
joined. **Per-connection timeout: gitea #193, S1b, CLOSING G6/G9** — each
connection's `sock_read` now carries `read_timeout` (default 30s), so a
slow or hostile peer that sends nothing gets a `408` and its own handler
task ends promptly instead of pinning the accept loop's own join
indefinitely; see this file's raw-socket section above for the
`timeout=`/`IoError` mechanics and `http.velo`'s own docstrings for why a
SPAWNED `serve`/`serve_ready` call must still name `read_timeout`
explicitly even though the parameter has a default. A generic driver like this is not the
only pattern: a program with different needs (TLS, which does not exist
yet; or a single typed state parameter simpler to bind directly) writes
its own accept loop by hand against `listen`/`accept`/`read_request`/
`write_response` instead — `native_socket_move_accept_loop`'s own shape,
and the pattern `docs/classifier-app-design.md`'s `classifier_serve.velo`
listing uses. See `examples/http_hello.velo` (a self-contained `serve`/
`Handler` demo) and `docs/http-module-notes.md`
for the full argument, including the recorded delta from that dream
listing.

See `docs/http-module-notes.md` and
`docs/http-server-design.md` for the full design.

**Readiness signal (gitea #241).** `serve` has no hook between its own
`listen()` and the first `accept()` a caller could observe, so an
in-process test or supervisor that wants to know the listener is bound
before it `connect()`s uses the sibling entry point instead:
`http.serve_ready(port: int, h: Handler, ready: Chan[int], max_conns: int
= 0, read_timeout: int | None = default_read_timeout_ms, write_timeout:
int | None = default_write_timeout_ms, stop: Chan[int] = Chan(), drain_timeout: int
= default_drain_timeout_ms) -> int ! IoError` — the
SAME accept loop, plus one `send(ready,
port)` — the bound port, exactly once — the instant `listen()` returns,
before the first `accept()`. A caller `recv`s once on its own `Chan[int]`
and connects deterministically, no sleep-and-retry guess (the same
`Chan[int]` ready-signal shape `docs/loopback-tests.md` documents for a
test's own `listen()`, generalised to this module's). `serve` carries every
OTHER parameter identically (including `stop`/`drain_timeout`, gitea
#307 below) but stays readiness-free by choice, not by a native-lowering
limitation — see `http.serve`'s own docstring for why a `Chan[int]`
default DOES lower natively with the argument omitted (gitea #251's fix is
general, proven for a constructor-valued default too) and why readiness
specifically still gets its own sibling entry point regardless. Both entry
points SYNC-CALL (never spawn, gitea #284) a module-private `_serve_loop`
— `h`'s static type is the `Handler` PROTOCOL and `listener`'s is a
BORROWED `Socket`, both admitted across that sync-call-to-async crossing
(gitea #248/#284) — see `src/velo/lang/stdlib/http.velo`'s
`_serve_loop`/`serve_ready` docstrings for the full argument.

**Native TLS: `serve_tls`/`serve_ready_tls` (gitea #460).**
`http.serve_tls(port: int, ctx: TlsContext, h: Handler, max_conns: int = 0,
read_timeout, write_timeout, stop, drain_timeout) -> int ! IoError` and
`serve_ready_tls(port, ctx, h, ready, ...)` are the two entry points above
over TLS: the same accept loop (a module-private `_serve_loop_tls`, edited in
lockstep with `_serve_loop`), each connection a `_handle_conn_tls` that
begins a session from `ctx` (a `tls.server_context`, MOVED in: the server
frees it after every handler has finished, so the caller must not
`close_context` it -- a later use is a compile error), runs the handshake
bounded by `read_timeout`, and
answers ONE request (the TLS path stays close-per-request) -- a SOURCED
response (`response_source`, below) pulled chunk by chunk exactly as
`serve` pulls one. No `ws=` yet.
Under `--cores N` the handlers are placed across the cores, each borrowing
the context the loop owns (see "Scaling across cores").

**Graceful stop (gitea #307).** `serve`/`serve_ready` both take a trailing
`stop: Chan[int] = Chan()` a caller `send`s on (never `close`s — see
below) to ask the accept loop to stop ACCEPTING, let in-flight connections
finish on their own for up to `drain_timeout` (default
`default_drain_timeout_ms`), then cooperatively end whatever is still
outstanding. The loop checks `len(stop) > 0` — a non-blocking peek at the
channel's queued-value count, never consuming it, the SAME primitive this
module's own readiness signal already uses (`len(ready) == 0`) — once per
iteration, alongside a TIMED `accept(listener, timeout=...)` (see the
raw-socket section's own "A deadline on `accept`" above) so an idle
listener still returns control periodically; on `stop`, the listener is
`close`d immediately (refusing a new connection from that instant, even
during the drain below, not only once the call has returned), `sleep
drain_timeout` runs (every in-flight connection keeps running untouched)
then `d.cancel()` cooperatively ends whatever is still outstanding. The
sleep is UNCONDITIONAL — a graceful stop always costs the full
`drain_timeout`, even with nothing in flight; this is a scope choice (the
mechanism bounds the wait, it does not minimise it) rather than an
oversight. A caller that never uses `stop` sees no behaviour change and no
added latency at all (an earlier draft raced a one-shot watcher task
against the timed `accept` via `select`, measured adding real per-accept
park time; the `len()` check replaced it before shipping) — see
`_serve_loop`'s own docstring for the complete mechanism.

**Keep-alive: PERSISTENT connections (gitea #195), superseding DEC-HTTP-5's
"one request per connection, respond `Connection: close`".** `_handle_conn`
now serves MULTIPLE requests off one accepted connection, closing only
when: the request carries `Connection: close`; the request is HTTP/1.0
(`parse_request` now accepts `HTTP/1.0` alongside `HTTP/1.1`) and did not
ask for `Connection: keep-alive`; the HANDLER's own response carries
`Connection: close` (a per-response opt-out, never a per-response opt-IN
where the request/version already said close); a parse failure
(400/431/414/413/505, gitea #308, answered then closed unconditionally);
a read TIMES OUT on a request AFTER
the first (an idle keep-alive connection closes SILENTLY — no `408` — the
NORMAL end of its life, unlike a slow FIRST request's read timing out,
which still answers `408`, gitea #193's unchanged contract); or the peer
closes (EOF) with nothing yet read for a new request, on any request after
the first. `max_conns` keeps counting ACCEPTED CONNECTIONS, never
requests — a keep-alive client sending many requests over one connection
still counts once. PIPELINING: bytes read past one request's end (the
client sent a second request before reading the first reply) are not
dropped — the per-connection buffer carries them into the next parse
attempt, which is tried BEFORE issuing a new read, so a fully-pipelined
next request already in hand needs no extra `sock_read` at all. There is
no public "read another request off this open connection" primitive: the
gitea #110 Socket-move rule (an async task's `Socket` argument is moved
into it and closed at its own terminate) makes a repeatable external call
on a still-open connection structurally impossible, the same reason
`_handle_conn` already had to inline `read_request`'s own accumulation
loop rather than call it — so the per-connection loop, and its buffer,
live inside `_handle_conn` alone; `read_request`'s own public signature
and single-shot behaviour are unchanged. The TLS server path
(`read_request_tls`/`write_response_tls`) stays close-per-request even now
that `read_tls`/`write_tls` carry deadlines (gitea #253/#330) — `read_timeout`
bounds each of `read_request_tls`'s OWN reads (the same way it always bounded
`read_request`'s), which closes gitea #253's slow-client gap on the TLS path
too, but reusing the connection ACROSS requests still needs the TLS server
driver's own accept-loop/connection-reuse shape built onto it — the `_handle_
conn` twin `read_request_tls` would need to actually stay open between
requests — which is unbuilt, scoped-out follow-up, not a gap in the timeout
itself. See `docs/http-module-notes.md`'s KEEP-ALIVE
section (DEC-195-1 through DEC-195-4) and `docs/http-server-design.md`'s §7
item 8 for the full design and the pins.

**Chunked transfer encoding (gitea #196).** REQUEST bodies encoded
`Transfer-Encoding: chunked` are decoded automatically — `parse_request`/
`read_request`/`_handle_conn` all widen through the same shared
`_parse_prefix`, so a chunked body works exactly like a `Content-Length`
one from the caller's side: `req.body` is the fully de-chunked bytes, and
the accumulation loop works across `sock_read` chunk boundaries (the
decoder is a function of whatever prefix has arrived so far, and RESUMES
at the last complete chunk boundary on each retry rather than re-decoding
from the body's start — O(chunks) per request, not O(reads × chunks)).
Two REFUSING postures, not lenient ones: `Transfer-Encoding` together with
`Content-Length` is a `400` (RFC 9112 §6.3 permits treating
`Transfer-Encoding` as authoritative instead, but this module takes the
stricter, request-smuggling-averse reading, since it is meant to sit
behind a reverse proxy); any coding other than exactly `chunked` (`gzip`,
a codings list, an EMPTY value -- presence, not value, is what is
checked) is a `501`, and a duplicated `Transfer-Encoding` or
`Content-Length` line is a `400` (the CL.CL desync shape). SIZE POLICY
extends unchanged:
`max_body_bytes` bounds BOTH the de-chunked total and the raw ENCODED
byte count (framing overhead included) independently, and an oversize
chunk is refused off its declared SIZE LINE alone — never reading that
chunk's data first.
For the WRITER side, `http.response_stream(status: int, chunks: List[str])
-> Response` builds a `Transfer-Encoding: chunked` response from a
pre-computed list of pieces — `serialize_response`/`write_response` render
and write it exactly like any other `Response` (still one `sock_write`),
each piece framed as its own `<hex-size>\r\n<bytes>\r\n` chunk followed by
the `0\r\n\r\n` terminator. For a caller with DIRECT `Socket` access (a
hand-written accept loop, not `Handler`/`serve()`, which never exposes the
connection) that wants a chunk written to the wire the INSTANT it is
produced, `http.write_response_chunked(s, status, headers, keep_alive)` /
`http.write_chunk(s, data)` / `http.write_chunk_end(s)` are the genuinely
incremental sibling — call the first once, `write_chunk` per piece, then
`write_chunk_end` exactly once. See `src/velo/lang/stdlib/http.velo`'s
module docstring CHUNKED TRANSFER ENCODING / STREAMED RESPONSES sections and
`docs/http-server-design.md`'s §7 for the full design and the pins.

**Incremental bodies through `Handler`/`serve()` (gitea #257).** A handler
whose body is produced while it is sent (an inference endpoint emitting
tokens as it decodes them) returns `http.response_source(status, src)`,
where `src` is any struct satisfying `protocol ChunkSource: def
next_chunk(mut self) -> str`. The server writes the head, then calls
`src.next_chunk()` and writes its answer as one wire chunk BEFORE asking for
the next, until it answers `""`, then the terminator — so the client sees
chunk N before chunk N+1 exists:

```python
struct Tokens:
    """Decode one token per call."""
    i: int

    def next_chunk(mut self) -> str:
        """The next token, or "" at the end."""
        if self.i >= 3:
            return ""
        self.i += 1
        time.sleep(100ms)  # stand-in for decoding
        return "tok" + str(self.i) + " "

struct Generate:
    """The endpoint."""
    def handle(self, req: Request) -> Response:
        """Stream the tokens."""
        return response_source(200, Tokens(0))
```

`next_chunk` may park. Back-pressure is one chunk deep: the next pull waits
for the previous chunk's write, which parks while the client is not
reading, and `write_timeout` bounds EACH write of the stream. A failed
write — the client went away, or stopped reading past `write_timeout` —
stops the pulls at once and closes the connection: the source is never
resumed, which is how a disconnect cancels the producer. A `HEAD` request
gets the head and never pulls. Keep-alive works as for any response. The
binary twin is `response_source_bytes(status, src)` with `protocol
BytesChunkSource: def next_chunk_bytes(mut self) -> bytes` (`b""` ends it).
Only a server's connection loop pulls a source (`serve`'s, and over TLS
`serve_tls`'s since gitea #460): `serialize_response`,
`write_response` and `write_response_tls` FAULT on a sourced `Response`
(a hand-written loop drives one with `write_response_chunked`/`write_chunk`/
`write_chunk_end`). `len` and `send` on a channel field of the source are
fine; a `next_chunk` that RECEIVES from a channel pins the server's
connection tasks to one core under `--cores N` (`--why-pinned` says so), and
`recv(self.<field>)` does not lower natively yet.
Behind Nginx, set `proxy_buffering off;` (or the response header
`X-Accel-Buffering: no`) so Nginx forwards each chunk as it arrives.
Design: `docs/http-server-design.md` section 12.

**Binary bodies (`bytes`, gitea #363).** The read path was always
byte-exact (`str` is a length-counted byte buffer), so a NUL or `\xff` in an
upload arrives intact in `Request.body`; `http.request_body_bytes(req) ->
bytes` hands it over as `bytes` (the same octets, never a failure). To ANSWER
with bytes, `http.response_bytes(status, body: bytes) -> Response` (`Content-
Length: len(body)`, `Content-Type: application/octet-stream` -- override it
with `response_set_header`) and `http.response_stream_bytes(status, chunks:
List[bytes])` (chunked, an empty piece skipped) give the `Response` a
`Bytes` or `ChunksBytes` body. A `Response`'s `body` is one `http.Body`, a
sum whose variant says how it goes on the wire (gitea #1133, DEC-1133-9):
`Text(text)` and `Bytes(data)` under a `Content-Length`, `Chunks(pieces)`
and `ChunksBytes(pieces)` computed ahead and `Pulled(source)` and
`PulledBytes(source)` pulled while written, each chunked; every
constructor (`response`, `response_json`, `response_stream`,
`response_source`, ...) builds the matching variant, and a handler test
reads a text body with `match r.body: case http.Text(text):`. Every writer
(`write_response`, the server
driver, `write_response_tls`) renders through
`http.serialize_response_bytes(r, keep_alive, head) -> bytes`, which takes
either kind; `serialize_response` (`-> str`) keeps its output for a text
response and FAULTS on a binary one, since only the validating `decode()`
turns `bytes` into `str`. A hand-written accept loop streams binary chunks
with `http.write_chunk_bytes(s, data: bytes)`. Design and rulings:
`docs/http-server-design.md` section 10.

**Routing (gitea #194, DEC-HTTP-4's optional S6).** `http.Router` is a
`Handler` that dispatches on method+path: `mut r = router()`, then
`route(r, "GET", "/", Hello())` / `route(r, "POST", "/echo", Echo())`
append rows (each `h` any struct implementing `Handler`), and `r` goes to
`serve`/`serve_ready` exactly where a single handler went. The first row
equal on BOTH method and path (the target's `?query` is stripped before
matching and left in `req.path`; otherwise exact and case-sensitive -- no
patterns or path parameters, no implicit `HEAD`-for-`GET`, no automatic
`OPTIONS` yet) answers through its own handler; a registered path with
no matching method is `405 Method Not Allowed` with an `Allow` header
listing that path's methods once each; no matching path is `404`. Pure velo, no new
C -- `examples/http_routes.velo`. It did cost one emitter fix: a struct
that implements a protocol AND dispatches through that same protocol
inside its implementing method (a composite -- `Router.handle` calling
`r.h.handle(req)`) stack-overflowed the C backend's "may this dispatch
park?" walk, which reset its call-graph depth budget on every hop instead
of spending it; fixed at the root and pinned socket-free.

**Resources — a STATEFUL handler is a task (gitea #207).** `serve`
deep-copies a `Handler` into every connection, so a `Handler` cannot keep
state across connections. A struct implementing `http.Resource` (`def
handle(mut self, req: Request) -> Response` — `Handler`'s sibling, the one
line of difference is `mut self`, and receiver mutability is part of a
protocol's signature, so the two never overlap) runs as ONE task the
program spawns itself, `spawn serve_resource(Counter(0), inbox) inside d`,
answering every request on a request channel `inbox: Chan[Request,
Response]` in order; `mount(r, "/counter", inbox, max_queue=32)` makes a
router send every request at that prefix or below — any method; the
resource answers its own 405 — to it through `ask`, so mutations are
serialized by construction. Exact `route` rows win over a mount, the
longest mounted prefix wins among mounts, `path_tail(req.path, "/counter")`
gives the resource the part below its mount, and `max_queue` (1024 by
default, `0` for no cap) answers `503` + `Retry-After: 1` once that many
calls are queued. A call the resource has not answered within
`ask_timeout` (30 s by default, the wait in the queue included) is answered
`504`; the call stays queued and the resource still runs it, its answer
dropped, so a 504 does not mean the request had no effect.
`ask_timeout=None` waits with no bound; 0 or a negative one faults. The
resource is
the program's child, not the server's: a `stop` does not end it;
`d.cancel()` after the server has stopped does, quietly (a cancelled child is
not a fault; `close(inbox)` also ends it, but its `recv` faults and the
Domain's `isolate=True` logs one contained-fault line). Until #447 S3 a router with a mount
pins its server's connection tasks to the accept loop's core
(`--why-pinned` says so). `examples/http_counter.velo`; the compiler half
— a `Router` that parks dispatches through a protocol it satisfies — is
the "callee may reach ITSELF" rule under sync calls above.

**WebSockets (the `websocket` module + `http`'s `ws=`, gitea #206).** A
server opts in by handing `serve`/`serve_ready` a second protocol value,
`ws=`, implementing `http.WsHandler` -- `accept(self, req) -> Response` and
`session(self, s: Socket, req) -> int`. For a request `http.is_upgrade`
recognises (a `GET` over HTTP/1.1 with `Connection: upgrade`, `Upgrade:
websocket` and a `Sec-WebSocket-Key`), `accept` decides by the status it
returns: `101` (`response(101, "")`) upgrades, `http.pass_through()`
(status 0) hands the request to the ordinary `Handler`, anything else is
written as the refusal. After a 101 the server checks the protocol itself
(`Sec-WebSocket-Version` other than 13 is `426`, a malformed key or bytes
pipelined behind the handshake `400`), writes the `101 Switching Protocols`
head with `Sec-WebSocket-Accept: http.accept_key(key)` (base64 of SHA-1,
from the pure-velo `hashlib`/`base64` modules), and calls `session` in the
same per-connection task with the socket BORROWED; when it returns, the
server closes TCP. The default `ws=NoUpgrade()` passes everything through,
so a server without `ws=` is byte-identical to one from before.

The session drives the connection with FREE FUNCTIONS over that socket (there
is no `WebSocket` object yet): `ws_recv(s) -> WsMessage ! WsError` reads one
complete message -- `kind` is `TEXT`, `BINARY` or `CLOSE`, with `text`,
`data` or `close_code`/`close_reason` -- assembling fragments, answering
pings, swallowing pongs and echoing a Close itself; a protocol violation
SENDS the matching Close (1002, 1007 bad UTF-8, 1009 over
`max_message_bytes`, decided from the frame header, or a message in more
than 1024 frames; 1008 for more than `max_control_frames` pings and pongs
in one call, 64 by default, or a message not complete within
`message_timeout` of its first byte, 60 s by default) and fails
`WsError(msg, close_code, io_code)`. A timeout before the next message
starts (`WsError(_, 0, 1504)`) is not fatal -- ping (`ws_ping`) and read
again. `ws_send_text`, `ws_send_binary`, `ws_ping` and `ws_close` send one
frame each; after your own `ws_close`, read the peer's answer with ONE
`ws_recv(s, closing=True)`: it drops data still in flight, returns the
CLOSE without replying to it, and fails `WsError(_, 0, 1504)` past
`close_timeout` (5 s by default). The client side is `ws_connect(host,
port, path) -> Socket ! WsError` (the connect, the request's write and the
whole response head each within `io_timeout`; the socket is yours to
`close`), then `ws_recv(s,
expect_masked=False)` and the sends with `mask=True` -- a client masks, a
server never does (RFC 6455 §5.1).
Everything is velo and lowers natively; `examples/ws_echo.velo` is a
self-contained echo server and client. `websocket` imports `secrets` (OS
entropy for the client's mask keys, a registry row) and `tls` (`@extern`), so
on the VM it needs libffi; the C backend does not. Over TLS (`wss://`) the
same functions take a `tls.TlsConn` and end in `_tls` (`ws_recv_tls`, `ws_send_text_tls`,
`ws_send_binary_tls`, `ws_ping_tls`, `ws_close_tls`); a client calls
`ws_connect_tls(ctx, s, host, path)` over a socket it connected and gets the
session back (close it before the socket). A wss server is a hand-written
TLS accept loop -- `examples/classifier_serve.velo`'s `/stream` is one.
**Server push** (gitea #461): a session that streams progress to the client
while still reading from it waits in ONE `select`: `case readable(s):` for
client traffic and `case line = await nxt:` for the next line, where `nxt`
is a child parked on the progress `Chan`. Use a fresh `with Domain()` per
pushed line (or rebind one `nxt` in a single Domain). The
full recipe is in docs/websocket-design.md §6.3; it replaces the timed-read
tick and its `len(chan)` drain.
See `docs/websocket-design.md`.

```python
from http import Request, Response, response, pass_through
from websocket import ws_recv, ws_send_text, WsError, TEXT, CLOSE

struct Echo:
    """Upgrade /echo; echo text back."""
    def accept(self, req: Request) -> Response:
        """101 for /echo, the ordinary handler for the rest."""
        if req.path == "/echo":
            return response(101, "")
        return pass_through()

    def session(self, s: Socket, req: Request) -> int:
        """Echo until the peer closes."""
        while True:
            m = ws_recv(s)
            match m:
                case WsError(msg, close_code, io_code):
                    return close_code
                case got:
                    if got.kind == CLOSE:
                        return got.close_code
                    if got.kind == TEXT:
                        sent = ws_send_text(s, got.text)
        return 0

# serve(8080, Pages(), ws=Echo())
```

**TLS over an accepted TCP connection (the `tls` module, gitea #126/#127/
#128).** Server side only in v1 (DEC-CLS-4a): `tls.server_context(cert_path,
key_path) -> TlsContext` mints one context from a PEM certificate chain and
its PEM private key (paths only -- never compiled in), `tls.accept_tls(ctx,
s: Socket) -> TlsConn ! TlsError` begins a session over an already-accepted
`Socket` (the handshake has NOT run yet), and `tls.handshake_tls(c) -> bool !
TlsError`, `tls.read_tls(c, max) -> str ! TlsError`, `tls.write_tls(c, data)
-> int ! TlsError` drive it, PARKING the calling task on the fd exactly as
`sock_read`/`accept` do -- a TLS handshake or record read that must wait for
the peer never blocks the whole scheduler thread. `tls.close_conn(c)` /
`tls.close_context(ctx)` release a session/context (NOT `close`: importing a
module task over that builtin name would shadow it for the whole importing
file -- see `src/velo/lang/stdlib/tls.velo`'s module docstring). Every
peer-caused failure -- a bad certificate, a broken connection, a protocol
violation -- is a `TlsError` VALUE, never a fault; the one fault is a
non-positive `max`, `sock_read`'s own posture. `tls.available() -> bool`
tells whether this velo was built with a TLS backend at all (a build with no
OpenSSL compiles the shim's not-supported arm; every operation then answers
`TlsError`). See `examples/tls_echo.velo` and `src/velo/lang/stdlib/
tls.velo`'s module docstring for the full design, including the lower-level
step-by-step `@extern` rows underneath these `@native` parking operations.

**`http.read_request_tls`/`http.write_response_tls` (gitea #128, C17)** are
the TLS twins of `read_request`/`write_response`: the same `Request`/
`Response` shapes and the same `parse_request`/`serialize_response` wire
format, over a `tls.TlsConn` instead of a raw `Socket`. Both drive the
handshake themselves (`tls.handshake_tls`, idempotent) before their first
read/write, so a caller that got its `TlsConn` from `tls.accept_tls`
(begin-only -- see above) needs no separate handshake step of its own
(DEC-C17-1). A `TlsError` raised during `read_request_tls`'s accumulation
loop becomes an `HttpError` (the same "an unreadable peer is a 500, a
mid-request close is a 400" mapping `read_request` gives `IoError`; a peer
that hangs up mid-request is told apart from every other TLS failure by
`tls.last_error_is_peer_close()`, never by its message text);
`write_response_tls` stays a `TlsError` (there is no `HttpError` for a
*write* failure, matching `write_response`'s own `! IoError`) and LOOPS on
the remainder, since `tls.write_tls` may write less than it is given. One
`route(req) -> Response` handler therefore serves either transport by
calling whichever pair matches the accepted connection --
`docs/classifier-app-design.md`'s `classifier_serve.velo` listing is the
worked example, and `http.velo`'s "TLS twins" comment section (the block
directly above `read_request_tls`, not the module docstring) records the
pre-existing native-lowering fences that listing's exact shape ran into, and
what became of each: a park call used as a `match` SUBJECT (gitea #156/#167,
in #131's park-inside-an-arm class) now lowers, and so does the bare
`write_response_tls(c, route(...))` STATEMENT itself (gitea #169) -- the
callee is no longer the obstacle. The one level deeper than that -- 
`write_response_tls` FORWARDS its `Response` argument to `serialize_response`,
which reads `r.headers` (a `List[Header]` FIELD) by iteration, not only its
scalar/str fields -- is CLOSED too (gitea #155): the by-ref-FIELD read-only
proof now admits that exact iteration shape (the loop body makes no other
mention of `r` itself, and every use of the loop variable is itself a
scalar field read), so `call_to_async_ok`'s by-ref-ARGUMENT proof
accepts the forward end to end. See `docs/classifier-app-design.md`'s "#155
AS LANDED" note for the up-to-date `--why-not-native` trace (now empty for
this shape) and a real loopback-TLS transcript of the fixed program.

**IMPORTING `http` NO LONGER LINKS OpenSSL** into a plaintext program
(gitea #166, DEC-LOAD-1). It used to: `http` does `from tls import …`, the
loader merges a module's whole declaration set rather than the names a
program reaches, and so `examples/http_hello.velo` — plaintext end to end —
carried 35 `tls` references in its emitted C and `-lssl -lcrypto` on
`velo --link-libs`. The C backend and both link/include flags are now handed
the program's **reachable** declarations only, so that example emits zero
`tls` references and prints no link libraries, while `examples/tls_echo.velo`
still prints both. See `docs/loader-pruning-design.md`.

**The HTTP client (`httpclient`, gitea #160).** A request/response
client beside the server, in its own stdlib module so a program that only
fetches pays for none of `http`'s server (it reuses `http.Header` and nothing
else):

```python
from httpclient import get, request, response_header, ClientError

match get("http://127.0.0.1:8080/hello", 5000):
    case ClientError(msg, code):
        print("failed:", msg, code)
    case r:                      # ClientResponse: status, reason, headers, body
        print(r.status, r.body, response_header(r, "content-type"))
```

`get(url, io_timeout=30000, ca="")` and `request(method, url, headers=[],
body="", io_timeout=30000, ca="")` return `ClientResponse ! ClientError`.
`ClientResponse` is `status`, `reason`, `headers: List[http.Header]` (names
lowercased, wire order), `body: str` and `reused: bool` (the request rode a
pooled keep-alive connection); `response_header(r, name)` is the
case-insensitive lookup (`""` if absent). Bodies are byte-exact both ways
(gitea #363): `response_body_bytes(r) -> bytes` hands the reply body over as
`bytes`, and `request_bytes(method, url, headers=[], body: bytes = b"",
io_timeout, ca)` / `client_request_bytes(calls, replies, method, url,
headers, body: bytes, io_timeout, ca)` send a `bytes` body (a NUL or `\xff`
included) -- the `str` forms encode theirs into the same wire. The scheme
is case-insensitive.
`ClientError(msg, code)` is a
VALUE, never a fault: `code` is one of `err_bad_url` (1), `err_connect` (2),
`err_tls` (3), `err_timeout` (4), `err_protocol` (5), `err_io` (6),
`err_too_large` (7), `err_bad_request` (8). A non-2xx status is a normal
response, not an error. Redirects are not followed. The request gets
`Host`, `User-Agent: velo-httpclient` and `Connection` (`close` for the free
functions, `keep-alive` through a session) (plus
`Content-Length` when there is a body or the method is POST/PUT/PATCH) unless
the caller names that header; a caller header with a bad name or a CR/LF/NUL
is `err_bad_request`. Replies are framed by Content-Length, chunked
Transfer-Encoding (trailers skipped) or end-of-stream; HEAD/204/304 carry no
body; interim 1xx replies are skipped (at most 16, then `err_protocol`); the
whole reply is capped at `max_response_bytes` (16 MiB). The body is gathered as a list of pieces and
joined once, so reading is linear in the reply size.

**TLS posture.** `https://` ALWAYS verifies the peer: the chain against the
PEM trust file `ca` names (a single certificate or a bundle) AND the
certificate's name against the URL host (also sent as SNI) —
`tls.client_context`'s posture, with no "verify nothing" switch. With
`ca == ""` the trust anchors are the **platform's**, chosen at run time in this
order: `$SSL_CERT_FILE` when it is set (it replaces the defaults, as in
OpenSSL; set but unreadable is `err_tls`); else the operating system's root
store where there is one — on Windows every certificate of the `ROOT` system
store (`tls.system_roots_context`, gitea #129 S4; an empty or unreadable store
falls through to the next step); else the first readable of
`/etc/ssl/certs/ca-certificates.crt`, `/etc/pki/tls/certs/ca-bundle.crt`,
`/etc/ssl/ca-bundle.pem`, `/etc/ssl/cert.pem`,
`/usr/local/share/certs/ca-root-nss.crt`. None found is an `err_tls` error
saying so — never a downgrade to http or to an unverified session. A program that reaches
`httpclient` binds `tls`, so `velo --link-libs` reports `-lssl -lcrypto` for
it even when it only fetches `http://`. A TLS connection that ends with no
`close_notify` is the end of the body ONLY for an until-close body (it has no
other end marker); anywhere else it is `err_io`, as a truncated reply must
be.

**Deadlines.** `io_timeout` bounds each individual read and write (the idle
bound `http.read_request` uses) and the TLS handshake as a whole (`handshake_tls(c, timeout=io_timeout)`, gitea #481:
a stalled TLS server is `err_timeout`), not the whole transfer. It also
bounds the parked `connect()`, name lookup included; `total_timeout` bounds
the whole request.

**Keep-alive: a `client_session`.** The free functions open one connection per
request. A pool of idle connections lives in a TASK, because a pool GROWN
or SHRUNK across a parking call cannot yet be a struct's field on the native
backend (a struct holding sockets does cross a parking call when the callee
only reads it or writes its scalar/str fields — gitea #454 — but not a
`List` field it appends to) — so the pool is owned by the one task that uses
it and spoken to over two channels:

```python
task drive(calls: Chan[ClientCall], replies: Chan[ClientReply]) -> int:
    n: int = 0
    match client_get(calls, replies, "http://host/a"):    # fresh connection
        case ClientError(m, c):
            n = 0 - c
        case r:
            n = 1
    match client_get(calls, replies, "http://host/b"):    # r.reused: same one
        case ClientError(m, c):
            n = 0 - c
        case r2:
            n += 1
    client_stop(calls)             # ALWAYS, on every path: it closes the pool
    return n

calls: Chan[ClientCall] = Chan()
replies: Chan[ClientReply] = Chan()
with Domain() as d:
    sess = spawn client_session(calls, replies, 8, 15000) inside d  # max_idle, idle_ms
    h = spawn drive(calls, replies) inside d
```

A session that never receives `client_stop` stays parked in its `recv` and
pins its Domain, so the driver stops it on every path (an early `!` out of the
Domain would leave it waiting). A caller cancelled between its send and its
receive leaves a reply behind; the next call drops it (replies carry the
call's id).

`client_get`/`client_request` take the `get`/`request` arguments after the
two channels. A connection goes back to the pool only after a framed
HTTP/1.1 reply without `Connection: close` and without bytes past its end; it
is keyed by scheme, host, port and `ca`; the pool holds at most `max_idle`
(0 = never keep one) and drops a connection unused for `idle_ms`. A reused
connection the server had already dropped is detected on first use and the
request replayed once per stale connection on a fresh one — idempotent
methods only (a POST surfaces `err_protocol`/`err_io`). One session serves one
call at a time: give each concurrent client its own. Every connection a
session holds, idle or in flight, is closed by a `defer` (a cancel included).

**The load generator (`apps-velo/httpbench.velo`).** `velo
apps-velo/httpbench.velo [--ka] URL [C [N [CA]]]` runs C concurrent clients
(default 8) x N sequential requests (default 100) with `httpclient.get` (with
`--ka`: through one `client_session` per client, reusing the connection) and
prints requests/s and p50/p99/max request latency; `--self [C [N]]` benches
the in-process stdlib server instead, `--self-tls CERT KEY [C [N]]` the same
over TLS against a minimal in-process TLS server using the fixture
certificate, and no argument is the timing-free loopback smoke
(`httpbench_smoke`; `httpbench_tls_smoke` is `--ka --smoke --self-tls CERT KEY 3 7`).
`--duration MS` (any mode but `--smoke`, where it is a usage error) runs the
clients for MS milliseconds instead of N requests each, so an uneven
client-to-scheduler spread does not set the wall time, and adds a `spread`
line (fewest and most requests one client made; `httpbench_duration_smoke`).
It exits 1 if any request failed.
Quote numbers only from a Release build on an idle box. The module lowers
natively and is parity-pinned on both backends (the `httpclient_*` cases in
`tests/lang_cases/codegen/`, all on ephemeral ports). The multi-core
web-server row of `bench/bench_multicore.c` (gitea #336 pass 2) can now be
built on it.

**File output.** `open(path, "w")` opens a file for writing (`"a"` appends,
`"x"` creates a new file and answers an `IoError` when the path exists;
the same `File ! IoError` union — an unwritable path is an IoError). The
mode is one of `"r" "w" "a" "x"` or a read-write `"r+" "w+" "x+" "a+"` (see
*Reading and writing one File*): any other string literal is a compile
error, and a computed one faults. `perm=` (an `int`, default `0o644`) is the
permission of a file the open creates: `open(".secret", "x", perm=0o600)`
never exists with a wider mode. It is passed to the operating system, so the
umask still narrows it; it is ignored when the file already exists, refused
with mode `"r"` or `"r+"` (which create nothing), must lie within `0o0..0o777` (a
literal outside is a compile error, a computed one faults), and on Windows
only its owner-write bit counts: without `0o200` the file is created
read-only. It is a keyword only: a third positional argument is refused,
so `open(p, "w", 1)` (Python's buffering) never means a permission. And
`print(x, …, file=f)` sends output to that File instead of stdout — the same
`print`, with a `file=` keyword.
`print` also takes `sep=` (put between the values, default `" "`) and `end=`
(put after the last, default `"\n"`), both a `str`, each at most once, after the
values: `print(a, b, sep=", ", end="")`. An empty string is used as given, so
`end=""` writes no newline; with no values `print(end="")` writes nothing. The
keyword expressions are evaluated after the values, in the order they are
written, like any call's arguments. Without the keywords the output is
byte for byte what it was. For **exact** output, `write(f, s)` writes the
string `s` verbatim — no newline, no rendering (the raw counterpart to `read`) —
and returns the byte count, so you can build a line or blob incrementally
(`write(f, "a"); write(f, "b")`). `close(f)` flushes any pending bytes and
releases it (so does teardown). A write to a File from `open` that fails
(a full disk) latches on the File and faults at its `close` or `with` exit
instead of at the write, unless `fs.sync` or `fs.close_checked` answered it
(the `fs` section). File writes are **cooperative**, like the reads:
a write to a slow pipe/socket whose buffer is full **parks** the task (on write
readiness) instead of blocking the scheduler, then resumes and drains the rest; a
regular file never blocks, so it completes in one pass and never parks. Reading a
write-mode File (or writing a read-mode one) is an error. See
`examples/write_file.velo`.

**Automatic close (`with open(...) as f:`).** A file (or any `open`-returned
resource) can be scoped to a block so it is **closed automatically** at block
exit — on normal fall-through, an early `return`, or a `break`/`continue`
leaving the block. The close is COMPILED INTO the exit edges on both
backends (nothing unwinds at runtime); a FAULT skips it, like every
cleanup, and kills the task:

```python
with open("report.txt", "w") ! as out:   # `!` propagates the IoError
    print("=== Report ===", file=out)
    write(out, "done\n")
# out is closed here on every non-fault exit
```

Several items share one block, `with open(a) ! as x, open(b) ! as y:`: they
open left to right and close right to left.

The exit closes as `close(out)` does, so a write to `out` that failed and
that nothing answered faults `write error` there, named at the item's
resource (`open(...)`); in a cancelled task, or while an earlier fault
unwinds, it is logged on stderr instead and the cancel or the earlier fault
stays the outcome (DEC-FILE-47, -49).

The header takes any File expression: `open(...) !` in a fallible task (the
desugared binding is a LET, so postfix `!` composes with no extra syntax),
or a handle already matched out of the union.

Internally it desugars to `out = open(...)` plus a block `defer:
close(out)` — the close rides the ordinary defer edges on both backends, pinned by the
`with_return_closes` parity case and the close-before-exit emitted-C
assertion.
**First-class functions (lambdas + closures).** A `lambda p0, p1, …: <expr>` is
an anonymous, single-expression function *value* — you can store it, pass it, and
return it. A lambda **captures** the variables it references from the enclosing
scope **by value** (a snapshot taken when the lambda is created), so a factory
task works:

```python
task make_adder(n: int) -> (int) -> int:
    """..."""
    return lambda x: x + n      # captures n

task apply(f: (int) -> int, x: int) -> int:
    """..."""
    return f(x)                 # call the function value

task main() -> int:
    """..."""
    add5 = make_adder(5)
    return apply(add5, 10)      # 15
```

Which variables a lambda captures is computed ONCE, over the checked
program, by the shared capture plan (`src/velo/lang/capture_plan.c`,
`--dump-capture-plan`; gitea #567 S0): a free name in the body that reads an
enclosing local -- not the lambda's own parameter, not a nested lambda's
parameter inside that lambda, not a comprehension's loop variable inside the
comprehension -- in walk order (first appearance; a comprehension's iterable
before its element). Both backends read that one list; a lambda may capture
at most 32 locals (a compile error on both).

A plain task name used as a value (`f = triple`) is a function too, so
higher-order tasks range over both lambdas and named tasks. A function type is
written **`(P0, P1) -> R`** (arrow syntax; `() -> int` for zero args, and it
nests: `(int) -> (int) -> int`). A lambda's parameter types are **inferred from
the expected type** — where a lambda is assigned to a typed variable, passed as a
typed argument (of a task, a constructor, a struct method, a function
value or `list.append`), or returned where a function type is declared, its params take
those types and the body gives the return; with no expected type a lambda with
parameters is a compile error (`f = lambda x: x + 1`: "cannot infer the type of
lambda parameter 'x'"). The expected type also flows
through a **list, tuple, or dict literal** to the lambdas inside it, so
`fns: List[(int) -> int] = [lambda x: x + 1, lambda x: x * 2]` infers each
element. The checker then verifies
call argument types and yields the declared return type. Function types are
assignment-compatible structurally and **invariantly**: every parameter and
the return must match exactly (an `any` position stays a wildcard). A call
through a function value reaches the function without a conversion, so an
`(int) -> int` does not fit an `(int) -> float` slot, nor a `(float) -> int` an
`(int) -> int` one (gitea #643); spell the widening as a lambda,
`f: (int) -> float = lambda x: dbl(x)`. A LAMBDA checked against an expected
function type **adopts** its return when the body is assignable to it (gitea
#654): int -> float, a struct (or the None literal) into a sum or protocol,
the None literal into a struct -- `shapes: List[(int) -> Shape] = [lambda n: Circle(n)]`. The one
conversion runs at the lambda's own return, so only a lambda adopts; the
function value it then is stays invariant like any other. The slot's return type
does flow INTO the body the way an annotation flows into an initialiser
(gitea #622): a nested lambda takes its parameter types from it (`outer: (int)
-> (int) -> int = lambda x: lambda y: x + y`, or a task declared `-> (int) ->
(int) -> int` returning `lambda x: lambda y: ...`), and a list / dict literal
body is typed by it (`lambda n: [Circle(n), Square(n)]` for a `List[Shape]`
return). **`Func`** is a reserved
name, not a type (gitea #621): there is no opaque function type, so name the
signature (`(int) -> int`). A local variable holding a
function shadows a task of the same name. A struct FIELD holding a function is
called directly, `o.f(x)` (gitea #620): the attribute resolves to the field
before any method, so it means exactly `g = o.f; g(x)`. A struct that has both
a function-typed field and a method of one name refuses that call (rename one);
a non-function field leaves a same-named method alone.
Both backends run closures (parity-locked); a closure can park (its captured
locals are heap-resident, so a `time.sleep`/`recv` deep inside a closure call resumes
correctly). A function value **crosses a task boundary by copying its
captures** (gitea #567 S4): as a `spawn` argument, an `await` result, a sync
call's result, or inside a struct / list / dict that crosses, the child (or
the awaiter) gets its own snapshot of the record, exactly as a struct argument
is snapshotted — a parent's later write to a captured list is invisible to
the child. The other direction is the same snapshot: a `mutates` function
value passed to a spawned task writes into the CHILD's copy of what it
captured, so the parent never sees those writes, exactly as a `mut List`
spawn argument's appends stay in the child. The copy keeps the record's
sharing: two captures (or two closures in one argument) that name one object
reach one copy of it in the child. To make a child's writes visible, pass the
state to the task as a `served` or `shared` collection argument, or return
the result (gitea #1881). Because of that copy a lambda may not capture a Socket, File, Chan,
Future or TlsConn (or a value holding one): bind what it needs from the handle
before the lambda, or pass the handle to the task as a parameter. Only a pure
function value is a channel element (a parking or mutating one is not, nor is
a struct or list holding any function value),
and a `select` capture of one runs on the VM only. See `examples/closures.velo`.

