<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The file API: census and a design for a better one (gitea #1356, #1358)

## Current state (2026-12-03): DEC-FILE-1..50 ruled; F1-F3 and RW built (0.1.4 done), P1, F4, F5, T1, L1, M1 (its macOS guard fixed, #1794), `path.fullmatch`, F6a and F6b built, F7 next

Status: DEC-FILE-1..27 ruled by the user 2026-11-26 as recommended EXCEPT
four, ruled (b): DEC-FILE-9 (read-write handles and `read_at`/`write_at`
now), -19 (`remove_tree`, `walk`, `glob` now), -24 (file I/O PARKS in v1),
-26 (locking and mmap now). Section 7 (the addendum) designs those four:
how a file operation parks, the new names as DEC-FILE-28..40, and the
revised slice plan, which REPLACES section 6. DEC-FILE-28..40 ruled the
same day as recommended EXCEPT DEC-FILE-33, ruled (b) in the board's
wording: `"a+"` is added beside `"r+" "w+" "x+"` (7.2). Where section 4 says
"synchronous", "not added" or "deferred" for those four, section 7 rules.
Asked by the user 2026-11-26 ("a census of missing file API and a real fix
... it does not have to match python ... let's make a better one").

What exists (section 1): the builtin `File` family `open read readline lines
write close stdin stdout stderr pipe print(file=)` plus `with <file>`, both
backends, Windows included; the `path` module's lexical `Path` and five stat
predicates plus a 128-entry directory cursor (`dir_*`). Creating a file
always uses mode 0644, `IoError.code` cannot say WHY an open failed, a
failed write is a fault, and a failed `close` is silently dropped.

What is missing, ranked (section 2): checked whole-file read/write; one-call
metadata with mtime; directory list/make/remove and rename/remove/copy (no
velo program can delete a file today); error kinds; exclusive create and a
create permission (#1358); seek/tell (#1356); temp dirs; sync and a
checked close; path gaps (home, absolute, resolve, readlink); Windows
non-ASCII and long paths.

The proposal (section 4), in one paragraph: keep today's builtins' names and
types (three behaviours change, each its own DEC); add `"x"` and `perm=`
to `open`; found ONE new module (working name
`fs`) holding every non-lexical operation as free functions over `str` paths
and `File` handles, built as velo over private `@native` registry rows (both
backends, no libffi, the `sys`/`regex`/`datetime` precedent of gitea
#1474/#1476); every operation that touches the outside world answers
`T ! IoError`, programmer errors stay faults; `IoError` keeps its two fields
and gains distinct codes plus an `ErrorKind` enum; `write_file` is atomic by
default; a write error latches on the File and is reported by a checked
`fs.sync`/`fs.close_checked` (#1006); every blocking call parks the task
(section 7.1, DEC-FILE-24 ruled (b)), and all of it goes through the `--file-root` seam (mutations through `*at` calls
beneath the root's dirfd).

Decisions: DEC-FILE-1..27 (section 5), each with options and a
recommendation. The ones that shape everything else: DEC-FILE-1 (module),
DEC-FILE-3 (free functions vs methods), DEC-FILE-10 (the write-error model),
DEC-FILE-14 (error kinds).

Slice plan (section 7.7, replacing section 6): F1 (#1358: `"x"` + `perm=` +
compile-time mode check), F2 (#1356: found `fs`, `seek`/`tell`, non-sticky
EOF) and F3 (error kinds) fit 0.1.4; RW (`"r+"`, `read_at`/`write_at`) is
the fourth 0.1.4 candidate. P1 (the park machinery) precedes every `fs` call
that can block, so F4 onward is built parking from the start.

Built: F1 (`"x"`, `perm=`); F2 (`fs` founded as `src/velo/lang/stdlib/fs.velo`
over the `fs` rows of `velo/lang/fslang.h`, the File-first row kind
`VELO_NAT_ARG_FILE_FIRST`, `seek`/`tell`, a regular file's end of input not
sticky, `IoError` 1410 for a File with no position; a fault in `fs` names
its line in `<fs>`); F3 (the 4.5 code table mapped from errno at every core
open, `fs.ErrorKind`, `fs.error_kind`; `error_kind` takes an `IoError`, so a
`case IoError(q, code)` arm rebuilds it: `fs.error_kind(IoError(q, code))`);
RW (the four `+` modes over one descriptor, `read_write` on the File,
`velo_lang_file_drop_read_ahead` before a write, `fs.read_at`/`fs.write_at`
as rows, `read_at`'s answer read back by `_at_status`; `"a+"` starts at
offset 0); P1a (the helper pool, `velo/offload.h`: a job holds the
submitter's and the helper's references, a release before the body ends
abandons it, the fulfil runs under the pool lock and a scheduler's detach
abandons the jobs homed on it, so a late helper never wakes a freed
scheduler; each job counts as an in-flight extern job, so an idle engine
polls for its fulfil); P1b (the file latch and the FILE PARK SITES,
`velo/lang/file_park_plan.h`, read by the wait walker, the cancel plan, the
VM compiler (`VELO_INSTR_FILE_PARK`) and the native gate; a regular file's
refill and drain at a site run as a job on a duplicate descriptor, a cached
read in place through `preadv2(RWF_NOWAIT)` (Windows has no such read, so
every site read there hops); the decline census unchanged at 233; the sites
are stamped on the nodes once per backend run, not rebuilt per plan; test
seam `VELO_OFFLOAD_TEST_DELAY_MS`; `VELO_FILE_NOWAIT=0`, which turns the
cached read off, is a documented setting, DEC-FILE-44 ruled (a)); P1c
(`VELO_NAT_PARK_OFFLOAD`, `velo/lang/cgoffload.h`: `fs.read_at`/`write_at`
park where every caller can take the park; 7.1 *Built so (P1c)*); P1d
(`print(..., file=f)` is a site, and the sites reach bare blocks: `with
<file>` bodies, a loop's `else`, an unpacking; and `match` arms; the
decline census stays at 233).
P1e (a read inside an expression in the nested read shape is a site; the
park hoist binds it to a temp natively). P1f (built: `x = open(...)`, with
or without `!`, its mode and `perm=` literals, is a site; the `open` row
carries offload ops over `velo_lang_open_call_t`, `velo/lang/file.h`, whose
job opens through the `--file-root` seam into a File of its own that the
finish moves into the task's pool; 7.1 *Built so (P1f)*). P1 is six
commits: P1a the pool, P1b the latch and the sites, P1c
`VELO_NAT_PARK_OFFLOAD`, P1d the first site widening (`print(file=)`,
`with` and `match` bodies), P1e reads in expressions, P1f `open`. F4 is
three commits:
F4a `stat`, `stat_file`, `Stat`, `FileType` (built: the rows `_stat` and
`_stat_file` answer one str each, DEC-FILE-45 (c), over the core seam
`velo_file_meta_rooted` / `velo_file_fd_meta`, `velo/file.h`; under a
root Linux stats through `openat2` `O_PATH` beneath the root's
descriptor, and a refusal is 1402, not "absent" as in `path`; the fs row
table gained an argument-kind column, so a row may take a `str` first;
the field is `kind`, DEC-FILE-46), F4b `list_dir` and `Entry` (built:
`_list_dir` answers "0" and one NUL-led record per entry, its type digit
and name, sorted by name bytes in C on the helper; `velo_dir_entry_t`
gained the entry's own `type`, from `d_type` or an `fstatat`
`AT_SYMLINK_NOFOLLOW` beneath the listed directory, so a link is
`SYMLINK` and nothing is followed), F4c `make_dir`, `remove_dir`,
`remove_file`, `rename`, `copy_file` (built: one int row each, a
destination's failure answered 10000 higher so the wrapper names `dst`,
over the core seam `velo_file_*_at` (`velo/file.h`, `file_mutate.c`) that
takes a BASE, the slot a session's cwd fills (7.8); under a root each opens
the PARENT through the root's chokepoint and acts on the leaf with the
`*at` call; Windows joins and checks the parent, then calls
`CreateDirectoryA`/`RemoveDirectoryA`/`DeleteFileA`/`MoveFileExA`
(`REPLACE_EXISTING`); `copy_file` is a read/write loop on two
descriptors on both platforms).
F5 is two commits: F5a `read_file`, `write_file`, `append_file` (built:
`write_file` and `append_file` are one int row, `_write_file(p, data,
perm, how)`, over `velo_file_write_file_at` / `velo_file_append_file_at`
(`file_mutate.c`): an atomic write opens the parent as the mutations do,
makes `.<name>.<random>.tmp` beside the leaf `O_EXCL`, syncs it and
`renameat`s it over the leaf (Windows `MoveFileExA` `REPLACE_EXISTING |
WRITE_THROUGH`), removing it on any failure; it keeps a replaced regular
file's permission, replaces a link itself, and refuses a device, FIFO or
socket (1400: `atomic=False` writes those). `read_file` is velo over
`open(p) !`, a File-first row `_read_all(f)` on read_at's job (the rest of
the File, a cached file read in the prepare, the rest on a helper through
a duplicate descriptor, Windows included) and `_at_status`, so the bytes
cross once into the arena and no status outlives the call); F5b `sync`,
`close_checked` and the latched write error (#1006; built: 4.3 *Built so
(F5b)*, DEC-FILE-47..49 ruled (a) 2026-11-28; a failed write to an `open`
File latches, `close` and a `with` exit fault "write error" (code 1411) on
an unconsumed latch, logged instead while a fault unwinds, in a cancelled
task and at a pool's free).
T1 `remove_tree`, `walk`, `glob` (built: 7.4 *Built so (T1)*), and
their matcher in public as `path.fullmatch(pattern, name)` (DEC-FILE-50
ruled (b) 2026-12-02: the matcher moved from `fs` into `path.velo`, and
`glob` calls it). L1 `lock`, `try_lock`, `unlock` (built: 7.5 *Built so
(L1)*). M1 `map_file`, `unmap`, mapped `read_at`/`write_at` and the
SIGBUS guard (built: 7.6 *Designed so (M1)*, which it follows; Windows
has no guard and needs none). F6a `temp_dir`, `make_temp_dir`,
`make_temp_file`, `path.home`, `path.absolute` (built: the temp dir and
home come from the current session's environment on both platforms
(Windows reads `TMP`, `TEMP`, `USERPROFILE` in `GetTempPathW`'s order,
then the Windows directory); a name is the dir, the prefix and 12 hex
digits of the OS random source (row `_temp_name`), made by the
`_make_dir` row or the `_write_file` row's exclusive create in a velo
loop that retries EXISTS, so both park, honour `--file-root` and a
World's overlay as those rows do; under a root an absolute temp dir
answers 1402, the sandbox's own rule, so "inside the root" means a
relative `TMPDIR`; `absolute` is velo over `is_absolute` and `joined`
against the session's cwd, row `_session_cwd`). F6b `chmod`, `readlink`,
`disk_free`, `fs.resolve` (built: 4.5 *Built so (F6b)*). F7 (Windows
UTF-16 and long paths, DEC-FILE-25) is next.
Next slice reads: sections 4.1-4.3, section 7's part for
the slice, the DECs it names, and section 7.7's row; an `os` session slice
(S6a) reads 7.8.

Evidence probes: `/var/tmp/velo-scratch/notes/fileapi-probe/` (p1, p2),
run with the branch's `build/src/velo` at 53a33b1e.

## 1. Census: what exists today

### 1.1 The builtin `File` family (global free functions, R11)

| Call | Type | Notes (evidence) |
|---|---|---|
| `open(path)` / `open(path, mode)` | `File ! IoError` | modes `"r" "w" "a"` only (`include/velo/lang/cgfile.h:224-231`); a bad mode is a runtime FAULT even as a literal (probe p2: `open(p, "x")` -> `runtime error: open() mode must be "r", "w", or "a"`; lang/ref-13-the-standard-library-str-the-stringificatio.md:392) |
| `read(f)` | `str` | whole remainder |
| `read(f, n)` | `str` | at most n bytes, `""` only at EOF, `n <= 0` faults (R95, naming.md:3314) |
| `readline(f)` | `str` | keeps `\n`, `""` only at EOF (#1292); CRLF read as `\n` on Windows |
| `lines(f)` / `for line in f` | `List[str]` / lazy | |
| `write(f, s)` | `int` | byte count; UNBUFFERED: drains to the fd before returning (`velo_lang_file_write_blocking`, `src/velo/lang/file.c:300-318`; the VM parks), and a failed write FAULTS (#1006; `velo_cg_write`, VM `IO_WRITE`) |
| `close(f)` | `None` | releases the fd; never fails: a pending-byte or close(2) error is silently dropped (`src/velo/lang/file.c:507-533`); idempotent (a second close does nothing) |
| `stdin() stdout() stderr()`, `set_std*`, `pipe()`, `pipe_writer` | `File` | per-task slots (docs/task-stdio-design.md) |
| `print(..., file=f, flush=)` | `None` | |
| `with open(...) ! as f:` | | desugars to a LET + block `defer: close(f)` (lang/ref-16-symbolic-dimensions-sock-fd-is-gone.md:634-652) |
| `input(prompt)` | `str ! EOFError` | |

Both backends: the VM through `IO_READ`/`IO_WRITE`/`PRINT` opcodes
(`include/velo/lang/vm_ops_io.spec`), native through the gate arms
(`src/velo/lang/codegen_gate.c:450-520`) and `cgfile.h`. Windows: the same
surface, byte streams, CRT descriptors that block (a regular file read never
parks on any platform; `src/velo/core/file.c:1064-1070`).

Creation mode is fixed: `O_WRONLY|O_CREAT|(O_APPEND|O_TRUNC)` with `0644`
(`src/velo/core/file.c:607-611`); Windows `_S_IREAD|_S_IWRITE`
(`file.c:1611-1618`). No `O_EXCL`, no read-write mode.

The read state: one reader buffer plus a cursor and a `done` latch
(`include/velo/lang/file.h:44-56`); nothing exposes or moves the offset.

### 1.2 The `path` module (`src/velo/lang/stdlib/path.velo`)

- Lexical: `Path` (`__str__ __eq__ __hash__ __truediv__`), `make joined
  is_absolute name parent suffix stem with_suffix parts sep`.
- Disk queries, total (a missing path is `False`/`0`, and a sandboxed escape
  reads as missing): `exists is_file is_dir size is_symlink`
  (path.velo:408-435).
  `size` is 0 for missing, directory and empty alike (#1133).
- Directory CURSOR: `dir_request dir_truncated dir_name dir_is_dir`
  (path.velo:66-101), int return codes `-1/-2`, capped at 128 rows
  (`VELO_PATHLANG_DIR_ROW_CAP`, `src/velo/lang/pathlang.c:133`; #1386).
- Shell-session cwd: `cwd_get cwd_set cwd_display` (never `chdir`, DEC-80-6).
- The cursor exists because a `@native` row cannot return a struct or a list
  (`include/velo/file.h:197-201`; return kinds
  `include/velo/lang/native.h:99-146`).

### 1.3 Errors

`IoError { path: str, code: int }`, ambient (`typecheck_annot.c:111-113`). Codes
are velo's, not errno: 1400 open, 1401 read, 1402 sandbox refusal
(`include/velo/types.h:224-235`), 1500/1501 sockets, 19xx subprocess. A
missing file, a permission refusal and a directory all read 1400. Patterns
take exactly two fields (probe p1: `case IoError(p):` -> "expects 2
field(s), got 1"), so a third field breaks every existing pattern. A
discarded `T ! E` is a compile error (probe p1: "this statement throws away
its result"), so changing `write` to `int ! IoError` breaks every bare
`write(f, s)` statement (106 `write(` sites in apps/modules/stdlib/examples).

### 1.4 What programs do instead today

- The loop board skips to an offset by READING and discarding everything
  before it, on a stats file #1356 measured at 47 MB
  (`apps-velo/loopboard.velo:403-418`) and shells out to
  `tools/box_probe.sh` for disk free and cwd links
  (`apps-velo/loopboard_box.velo:174`); its secret file is created in shell
  (#1358).
- The shell has no `mkdir cp mv rm` (#1122): there is no velo call that
  removes, renames or creates a directory. Lang cases shell out to `rm`/`mv`
  (`tests/lang_cases/codegen/45_task_stdio.velo:1312-1409`).
- `fileutils` checks `is_dir` before `open` because an open of a directory
  cannot be told apart from a missing file (`stdlib/fileutils.velo:48-53`).

## 2. What is missing, ranked by how often a real program hits it

Rank = how early a typical tool/server/script hits it (the PYGAP audit #1276,
the stdlib audit #1133, and the issues above), not how hard it is.

| # | Gap | Who hit it | Today |
|---|---|---|---|
| 1 | Checked whole-file read / write (`read_file`, `write_file`), atomic save | every config/save path; `edit` (#1006) | 4-6 lines of `match`+`close`; write errors fault |
| 2 | One-call metadata: size, kind, **mtime**, perm; of an open File too | loop board, `ls -l`, build tools, caches | 5 separate total predicates, no mtime |
| 3 | Directory list (no cap), make (`-p`), remove; rename / remove / copy a file | #1122, #1386, any tool writing output dirs | nothing (list capped at 128) |
| 4 | Error KIND: not found / permission / exists / is-a-dir / no space | every `match` on IoError | one code 1400 |
| 5 | Exclusive create + create permission (0600) | #1358 (secrets), lock files | 0644 only, no `O_EXCL` |
| 6 | seek / tell, read from an offset, follow a growing file | #1356 | read-and-discard |
| 7 | Temp dir / temp file | tests, scratch work | none (and wine/Windows paths differ) |
| 8 | flush / fsync / durable write | servers, databases-lite | `close` drops its error; nothing syncs |
| 9 | Path gaps: home dir, absolute, resolve (realpath), relative_to, readlink | CLIs | none (#1386 readlink) |
| 10 | Disk free | #1386 | shell-out |
| 11 | Recursive walk, remove tree, glob | build tools, `rm -r` | none |
| 12 | Permissions after the fact (chmod) | installers | none |
| 13 | Binary I/O as `bytes` | #123 | `str` is binary-tolerant, so reads work; typed `bytes` twins absent |
| 14 | Read-write handles, `read_at`/`write_at` | indexes, patch-in-place | none |
| 15 | Locking | multi-process coordination | none |
| 16 | Memory mapping | big read-only data | none |
| 17 | Symlink/hardlink creation, chown, set mtime | rare | none |

Windows specifics, independent of rank: (a) paths go to `_open` in the ANSI
code page (`file.c:1441`, `1462`), so a non-ASCII UTF-8 path text does not
open (the launcher already converts with `MultiByteToWideChar(CP_UTF8, ...)`,
`src/velo/core/launcher.c:482`); (b) no long-path (`\\?\`) handling; (c) the
CRT opens without `FILE_SHARE_DELETE`, so remove/rename of an open file
fails there and succeeds on POSIX; (d) CRLF is already settled: files are
byte streams, line readers drop `\r`, `print` writes `\r\n` (README.md
10806-10830). Large files: offsets are `int` (int64) and `_stat64` is used;
`read(f)`/`lines(f)` load everything, which `read(f, n)` already answers.

## 3. Lessons from other designs (brief)

- **Python** accreted four homes (`os`, `os.path`, `shutil`, `pathlib`) and
  two spellings of everything (`os.remove` / `Path.unlink`); mode strings
  (`"r+b"`) are compact but stringly-typed and only checked at run time;
  `whence` is an int; exceptions carry `errno`, and `FileNotFoundError`'s
  subclasses are what people actually match. What ages well: one-call
  `read_text`/`write_text`, `exist_ok`/`parents` keywords, `"x"` mode.
- **Rust** `std::fs`: one module; `OpenOptions` (typed, but a builder with
  invalid combinations found at run time); every call returns `io::Result`
  with an `ErrorKind` enum beside the raw OS code (ages very well);
  `fs::read_to_string`/`fs::write` one-shots; `create_dir_all`;
  `Metadata` struct from one call.
- **Go** `os` + `io/fs`: one-shots `ReadFile`/`WriteFile(perm)`,
  `MkdirAll`, `RemoveAll`, `errors.Is(err, fs.ErrNotExist)` (kind test
  beside the raw error, ages well); `os` also holds process/env (ages
  badly: a grab bag).
- **Zig** `std.fs.Dir`: every operation relative to a directory handle
  (`openat` family), which is TOCTOU-safe and capability-shaped; explicit
  error sets per call. Ages best for security, costs ergonomics for scripts.

Taken: one module for everything non-lexical (Rust/Go/Zig); checked
one-shots (Go/Rust); a kind enum beside a stable raw code (Rust/Go); keyword
options rather than a builder (velo has kwargs, so the Python surface of
Rust's semantics). Not taken now, but kept open: Zig's `Dir` handles, which
is where `--file-root`'s dirfd and #18's capabilities point (DEC-FILE-2).

## 4. The proposal

### 4.1 Shape

1. **Today's builtins keep their names and types** (DEC-FILE-23); `open`
   gains a mode and a keyword (4.2). Three behaviours change, each its own
   DEC: EOF stickiness on a regular file (DEC-FILE-8), when a write error
   surfaces (DEC-FILE-10), and which code a failed open carries
   (DEC-FILE-14).
2. **One new module** (DEC-FILE-1, working name `fs`) holds every operation
   that touches the filesystem beyond opening a stream: handle operations
   (`seek tell sync close_checked stat_file`), whole-file one-shots, metadata,
   directories, mutation, temp, disk. `path` stays the lexical module and
   keeps its total predicates.
3. **Free functions, R11 style** (DEC-FILE-3): `fs.seek(f, 0)`, not
   `f.seek(0)`. Paths are `str` (DEC-FILE-2), what `open` takes; a `Path`
   passes as `str(p)`.
4. **Outside world -> `T ! IoError`; programmer error -> fault.** The table
   in 4.4 is normative.
5. **Implementation**: `fs.velo` is velo over private `@native` registry rows
   (`_seek`, `_stat_request`, ...), so the VM needs no libffi and native code
   calls the same C (the #1474/#1476 precedent). A row answers a scalar or a
   negative code; the velo wrapper mints the `IoError`. Structs (`Stat`,
   `Entry`) are built in velo from a per-thread latch read by index, the
   `dir_*` precedent, because a row cannot return a struct or list
   (`file.h:197-201`). Invariant: the wrapper neither parks nor runs a
   `coop` loop (which yields on the VM) between the request and its reads,
   so the latch cannot be overwritten under it. The C goes in the runtime
   (`velo_lang_rt` beside `pathlang.c`, primitives two-armed in
   `src/velo/core/file.c`), since an app links it. Cost, unproven by the
   precedents (whose rows take only scalars and `str`): `VELO_NAT_ARG_FILE`
   is single-argument and used only by global rows (`native.c:2302-2306`),
   so `fs.seek(f, pos)` needs a new `velo_nat_arg_t` kind (a File, then an
   int) and a module-scoped `@native` row taking a `File` on both backends;
   F2 proves it first.
6. **Every operation goes through the `--file-root` seam**
   (docs/file-root.md): both ends of a rename/copy, the parent of a create,
   each step of a recursive walk. On the kernel arm a mutation opens the
   PARENT beneath the root (`openat2` `RESOLVE_BENEATH`,
   `O_PATH|O_DIRECTORY`) and acts on the leaf with the `*at` family
   (`unlinkat`, `renameat`, `mkdirat`, `fchmodat` with
   `AT_SYMLINK_NOFOLLOW`), which never follows a leaf symlink.
   `velo_file_root_resolve_path` (resolve-then-use, `file.h:257-267`) is the
   fallback arm only, documented as TOCTOU-shaped like file-root.md's 80-2
   note. `velo_file_root_open` is `static` (`src/velo/core/file.c:376`,
   `1428`), so F2/F4 add a new core seam rather than call it. A refusal is
   `IoError` code 1402 / kind `SANDBOX`.
7. **Parking** (DEC-FILE-24, ruled (b)): superseded by section 7.1. The
   text this item held (synchronous v1) was the unruled recommendation.

### 4.2 Opening: `"x"` and `perm=` (gitea #1358)

```python
f = open(".board-secret", "x", perm=0o600) !   # create new, fail if it exists
log = open("app.log", "a") !                   # unchanged
```

- `"x"`: write, `O_CREAT|O_EXCL` (Windows `_O_CREAT|_O_EXCL`); an existing
  path is `IoError` kind `EXISTS`. This is the umask-safe create #1358 needs:
  the file never exists with a wider mode (DEC-FILE-4).
- `perm=` (int, default `0o644`; only consulted when the open creates):
  POSIX passes it to `open(2)`, so the umask still narrows it, never widens.
  Windows: an absent owner-write bit (`perm & 0o200 == 0`) creates a
  read-only file, every other bit is ignored, documented (DEC-FILE-5).
  `perm=` on an `"r"` open is a compile error with a literal mode, and is
  ignored (it only matters at a create) with a computed one.
- A LITERAL bad mode becomes a compile error; a computed mode string keeps
  today's fault (DEC-FILE-6).
- Read-write modes: DEC-FILE-9 ruled (b); section 7.2 adds `"r+"`, `"w+"`
  `"x+"` and `"a+"` (DEC-FILE-33, ruled with `"a+"`).

### 4.3 Handle operations (gitea #1356)

```python
f = open(path) !
fs.seek(f, max(0, fs.stat_file(f) !.size - 65536)) !
for line in f: ...                  # the last 64 KiB
```

- `fs.seek(f, pos: int) -> None ! IoError`: ABSOLUTE position only
  (DEC-FILE-7); returning `pos` would only echo it. Windows uses
  `_lseeki64`/`_telli64` (LLP64: `_lseek` takes a 32-bit `long`).
  Relative is `fs.seek(f, fs.tell(f) + n)`, from the end is
  `fs.seek(f, size - n)`. `pos < 0` faults. Past the end is allowed (POSIX).
  A read-mode File drops its buffer and clears `done`; a write-mode File
  has nothing pending (writes are unbuffered); an `"a"` File faults
  (appends ignore the offset, so a seek there is a bug). Any File that is
  not seekable (a pipe, a terminal) answers `IoError` kind `NOT_SEEKABLE`
  (whether stdin is seekable depends on how the program was started: the
  outside world).
- `fs.tell(f) -> int`: the logical offset (the fd's offset less unread
  buffered bytes). On an unseekable File it answers the bytes consumed so
  far; on a closed File it faults, like every handle operation.
- **EOF is not sticky on a regular file** (DEC-FILE-8): a read after `""`
  tries again, so a growing file can be followed by re-reading. The test is
  the descriptor's type, not its origin: EOF stays sticky unless `fstat`
  says `S_ISREG` (a stdin redirected from a file is a regular file). A
  `follow` helper (rotation, truncation) is a
  later slice.
- `fs.sync(f) -> None ! IoError` (`fsync`/`_commit`) and
  `fs.close_checked(f) -> None ! IoError` (close, reporting what `close`
  drops today) (DEC-FILE-11). There is no `flush`: writes are unbuffered
  (1.1), so there is nothing to flush.
- The write-error model (#1006, DEC-FILE-10). Today a write error is known
  at the `write` that met it and FAULTS there; a close error and durability
  are invisible. Proposed: a failed `write`/`print(file=)` on a File from
  `open` LATCHES on the File instead of faulting, and later writes are
  dropped; `fs.sync` and `fs.close_checked` report and clear the latch as an
  `IoError` value. An explicit `close` or a `with` exit with an unconsumed
  latch FAULTS with today's message, so a script still dies loudly on a
  full disk. A File released by its pool without any close (no task
  context there, and natively no `velo__err`) LOGS the unconsumed latch to
  stderr, identically on both backends, rather than faulting. Scope: only
  `open`ed Files latch; `pipe()` ends keep their EPIPE rule
  (`cgfile.h:255-258`) and the `stdout()`/`stderr()` slots keep today's
  behaviour, so `prog | head` does not change. `write`'s type does not
  change (section 1.3: a type change breaks every bare `write`).
- **DEC-FILE-47 — a latch met while a fault unwinds.** A `with` exit or a
  `close` in a defer runs while the task already unwinds from another
  fault. (a) keep the body's first fault, log the latch; (b) report the
  latch instead. **RULED (a)** (user 2026-11-28).
- **DEC-FILE-48 — the latch's fault text.** (a) one message, `write error`,
  for a latch from `print(file=)` and from `write`; (b) record the site's
  kind at latch time. **RULED (a)** (user 2026-11-28): the latch does not
  know the site, and the close is where it is reported.
- **DEC-FILE-49 — the with exit of a cancelled task.** (a) log the latch,
  never fault; (b) fault, turning the cancel into a fault. **RULED (a)**
  (user 2026-11-28): a cancel is not the program's error.
- *Built so (F5b).* The latch is `File.latches` and `File.write_error`
  (`velo/lang/file.h`), one copy in `file.c`: `velo_lang_file_open_as` (and
  so an open at a park site, which takes the job's File) sets `latches`;
  every write path's failure (`velo_lang_file_write_step`, the offloaded
  drain's `file_job_finish_write`, the close-time flush) records the errno's
  IoError code (`velo_file_errno_code`) and drops the pending bytes, and
  `velo_lang_file_write` drops what follows; a closed File and a stage's
  cancel are never latched, so a write after `close` still faults. Neither
  backend gained an arm for the write: both call those. `close` on both
  backends is `velo_lang_file_close_faults` (VM `nat_close`, native
  `velo_cg_close_file`): it waits in place for a write job still out,
  closes, consumes the latch and asks the caller to fault
  `VELO_LANG_FAULT_FILE_WRITE_ERROR` with the code `VELO_ERROR_FILE_WRITE`
  (1411). `close` was already a fault position: a call statement may fault
  under the shared may-fault rule (fault_plan.h), so both backends already
  checked after it and the plan already named its row (a `with`'s close
  blames the item's resource, the desugared statement's position); no plan
  arm changed. DEC-FILE-47 needs no new path either: a fault in a defer
  while a fault unwinds is dropped through `velo_lang_fault_dropped` on both
  backends, which logs one of code 1411 (`velo_lang_write_error_log`).
  DEC-FILE-49 is the close's own check, `velo_task_running_cancelled()`
  (`velo/task_stdio.h`: the running task is `TERMINATING` or unwinding, the
  cleanup census's test, so a cancel cleanup that parked before the close
  still counts); there the close does not wait for a write job still out
  (its failure could only be logged). A pool's free logs a latch nothing
  consumed, after collecting a finished write job's failure (one still
  running is not waited for). `fs.sync` / `fs.close_checked` are File-first
  offload rows over `fslang.c`'s sync job: the prepare settles the File and
  takes the latch; `sync` then syncs a duplicate descriptor on the helper
  (a stream File flushes; a pipe or terminal answers 0), `close_checked`
  takes the File's own descriptor from `velo_lang_file_close_detach` and
  closes it there with `velo_file_fd_close_checked`; an abandoned call's
  free closes it.
- `fs.stat_file(f) -> Stat ! IoError`: `fstat`, for the size of what is open.

### 4.4 Fault or value (normative)

| Condition | Answer |
|---|---|
| missing path, permission, exists (`"x"`, `make_dir`), not a directory, is a directory, not empty, no space, quota, I/O error, sandbox refusal, not seekable | `IoError` value (kind in 4.6) |
| a literal bad mode, `perm=` on `"r"` | compile error |
| a computed bad mode, `seek` with `pos < 0`, `seek` on `"a"`, any read/write/seek/tell/sync on a closed File, reading a write-mode File | fault (as today); `close` stays idempotent |
| a latched write error never consumed by `sync`/`close_checked` | fault at `close`/`with` exit; logged if the File is released unclosed |
| `read(f, n <= 0)` | fault (as today, R95) |

### 4.5 The `fs` module surface (every name is a DEC)

```python
# whole file (DEC-FILE-12, -13)
fs.read_file(p: str) -> str ! IoError
fs.write_file(p: str, data: str, perm: int = 0o644,
              atomic: bool = True) -> None ! IoError
fs.append_file(p: str, data: str) -> None ! IoError
# handles (4.3)
fs.seek(f: File, pos: int) -> None ! IoError
fs.tell(f: File) -> int
fs.sync(f: File) -> None ! IoError
fs.close_checked(f: File) -> None ! IoError
# metadata (DEC-FILE-15, -16)
fs.stat(p: str, follow: bool = True) -> Stat ! IoError
fs.stat_file(f: File) -> Stat ! IoError
struct Stat: kind: FileType; size: int; modified_ns: int; perm: int
enum FileType: FILE, DIR, SYMLINK, OTHER
# directories (DEC-FILE-17, -19)
fs.list_dir(p: str) -> List[Entry] ! IoError         # sorted by name
struct Entry: name: str; kind: FileType
fs.make_dir(p: str, parents: bool = False, perm: int = 0o755) -> None ! IoError
fs.remove_dir(p: str) -> None ! IoError              # empty only
# mutation (DEC-FILE-18)
fs.rename(src: str, dst: str) -> None ! IoError      # replaces dst
fs.remove_file(p: str) -> None ! IoError
fs.copy_file(src: str, dst: str) -> None ! IoError   # contents + perm
fs.chmod(p: str, perm: int) -> None ! IoError
fs.readlink(p: str) -> str ! IoError
# temp and disk (DEC-FILE-20, -21)
fs.temp_dir() -> str
fs.make_temp_dir(prefix: str = "velo") -> str ! IoError
fs.make_temp_file(prefix: str = "velo") -> str ! IoError
fs.disk_free(p: str) -> int ! IoError
fs.resolve(p: str) -> path.Path ! IoError            # realpath (DEC-FILE-22)
# errors (DEC-FILE-14)
enum ErrorKind: NOT_FOUND, PERMISSION, EXISTS, NOT_DIR, IS_DIR, NOT_EMPTY,
                NO_SPACE, NOT_SEEKABLE, SANDBOX, OTHER
fs.error_kind(e: IoError) -> ErrorKind
```

Semantics worth stating:

- `write_file(atomic=True)` writes `<dir>/.<name>.<random>.tmp` beside the
  target, `fsync`s, renames over the target (`MoveFileExW(...,
  MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)` on Windows), and on
  replacing an existing file keeps its permission rather than `perm`. A
  reader sees the old or the new content, never half. `atomic=False` is a
  plain truncate-write (needed for a FIFO, a device, a hard-linked file, and
  a symlinked target: the atomic rename replaces the LINK rather than
  writing through it). An atomic write to a device, a FIFO or a socket
  answers 1400 rather than replace it with a file (F5a).
- `make_dir(parents=True)` succeeds when the directory already exists (Rust
  `create_dir_all`, Go `MkdirAll`); `parents=False` answers `EXISTS`.
- `rename` replaces an existing `dst` on both platforms; across filesystems
  it answers an `IoError` (kind `OTHER`, code naming `EXDEV`); it never
  silently copies. The shell's `mv` composes `copy_file` + `remove_file`.
- `list_dir` returns every entry (no cap, closing #1386's). The cap exists
  because C11 has no portable thread-local destructor, so heap held in a
  thread-local latch leaks at thread exit (`pathlang.c:125-132`). The
  uncapped listing is ONE row's answer, a str (DEC-FILE-45, below): nothing
  of it outlives the call in C. Never `.`/`..`, sorted by name bytes so output is
  the same on every filesystem and backend (DEC-FILE-17). `Entry.kind` is the
  entry's OWN type, never a symlink target (the sandbox rule of
  `velo_file_readdir_rooted`, `file.h:395-420`).
- **DEC-FILE-45 — how a row hands back a structured result.** (a) a
  per-task request record read by getter rows, freed at the next request
  and at teardown; (b) an opaque request handle into a per-scheduler table,
  released by the wrapper, a faulting wrapper's left to the scheduler
  finalizer; (c) one row answers the whole result as ONE str (a `Stat` as
  decimal fields, a listing as NUL-separated name and type records sorted
  in C), minted in the task's arena by the row's finish as `read_at`'s
  bytes are, and the velo wrapper parses it. **RULED (c)** (user
  2026-11-27): no C-side state outlives the call, so a fault or a cancel
  leaks nothing, and both backends share the one row.
- **DEC-FILE-46 — the type field's name.** `type` is a hard keyword (the
  `type X = A | B` sum declaration), so a field spelled `type`, as
  DEC-FILE-15 and the block above first had it, does not parse. (a) make
  `type` a soft keyword; (b) `kind` in `Stat` and `Entry`; (c)
  `file_type`. **RULED (b)** (user 2026-11-27): `st.kind ==
  FileType.DIR`, as DEC-FILE-17 already spelled `Entry`'s field, and
  `type` stays a keyword. It amends DEC-FILE-15's field name.
- `stat(follow=False)` is `lstat`. `modified_ns` is nanoseconds since the
  Unix epoch on both platforms (Windows FILETIME converted).
- `temp_dir()` is `$TMPDIR` or `/tmp` (POSIX), `GetTempPathW` (Windows).
  `make_temp_dir` is `mkdtemp` (0700); `make_temp_file` creates an empty
  0600 file with `O_EXCL` and returns its path (open it `"w"`/`"a"`). Under
  an active `--file-root` both answer `SANDBOX` unless `TMPDIR` lies inside
  the root (DEC-FILE-20); built (F6a) as the sandbox's own rule: an
  absolute temp dir is refused, a relative one resolves beneath the root.
- *Built so (F6b).* The core seam is `velo_file_chmod_at`,
  `velo_file_readlink_at`, `velo_file_disk_free_at` and
  `velo_file_resolve_at` (`velo/file.h`, `file_query.c`). Under a root
  `chmod`, `disk_free` and `resolve` open the whole path `O_PATH` beneath
  the root (Linux: `chmod` then acts through `/proc/self/fd`, `resolve`
  reads the descriptor's own name) or resolve, then check (the other
  arms), so a link leading out answers 1402 and nothing outside changes;
  `readlink` reads the leaf on its parent opened beneath the root, never
  following it. `resolve` answers the root's view, `/` for the root and
  `/a/b` beneath it, as `os.getcwd()` reads there: where the root lies is
  never told. Windows: `chmod` sets the read-only attribute on the leaf
  (a link itself), `readlink` reads a symbolic link's reparse point (a
  junction answers 1400), and under a root `disk_free` and `resolve`
  refuse a reparse point at the leaf (1402), as `stat` does. A World's
  overlay models none of the four: each is refused there (1412) and
  journalled. `chmod` is a mutation row; the other three answer `"0
  <text>"` from one query job, each an offload row parking at a site.
- `error_kind` maps the codes; the codes themselves stay ints and grow
  distinct values per kind (1403 not found, 1404 permission, 1405 exists,
  ...), with 1400 kept as "other open failure" so existing comparisons stay
  true where they were. The full table, numbered in `ErrorKind`'s order:
  1403 `NOT_FOUND`, 1404 `PERMISSION`, 1405 `EXISTS`, 1406 `NOT_DIR`, 1407
  `IS_DIR`, 1408 `NOT_EMPTY`, 1409 `NO_SPACE`, 1410 `NOT_SEEKABLE` (F2),
  1402 `SANDBOX`, and 1400/1401 `OTHER`.

### 4.6 Windows

- All path entry points (the existing `open` included) convert UTF-8 to
  UTF-16 and call the wide CRT/Win32 functions (`_wopen`, `CreateFileW`,
  `FindFirstFileW`, `MoveFileExW`), prefixing `\\?\` for a long absolute
  path (DEC-FILE-25). Until that slice, a non-ASCII path is a documented gap.
- The `--file-root` Windows arm canonicalises and prefix-checks with
  `GetFullPathNameA`/`GetFileAttributesA`/`FindFirstFileA` (`file.c:1186`,
  `1283-1348`, `1844`, `1922`); it converts in the same slice, so an entry
  point is never wide while its root check is ANSI.
- Per-call arms: `make_temp_dir`/`make_temp_file` are a random name under
  `GetTempPathW` created with `CreateDirectoryW` / `_wsopen_s(_O_EXCL)` in
  a retry loop (no `mkdtemp`); `disk_free` is `GetDiskFreeSpaceExW`;
  `readlink` reads a symlink reparse point and answers `IoError` for a
  junction or any other reparse tag; `chmod` is `SetFileAttributesW` over
  the read-only bit; `rename` is `MoveFileExW(MOVEFILE_REPLACE_EXISTING)`.
- Remove/rename of a file another handle has open answers `IoError` kind
  `PERMISSION` there (sharing violation) and succeeds on POSIX: documented,
  not emulated.
- `perm` maps only to the read-only attribute (4.2); `Stat.perm` reports
  `0o444` or `0o666` (plus `0o111` for a directory) so a program reading it
  behaves sensibly.
- Lang cases use RELATIVE paths and `make_temp_dir()` (CLAUDE.md wine rule).

### 4.7 Compatibility

- `open read readline lines write close stdin stdout stderr pipe print
  with`: names and types unchanged, nothing deprecated; the three
  behaviour changes are DEC-FILE-8, -10 and -14.
- `path.exists is_file is_dir size is_symlink`: kept (total predicates are
  the right tool for an `if`); `fs.stat` is the checked, one-call form.
- `path.dir_request dir_truncated dir_name dir_is_dir`: once `fs.list_dir`
  lands, they warn at each use until 0.2.0 and then go (the `gpu.cuda`
  precedent, lang/ref-11-where-it-s-going-the-vision-condense.md:171-174). Callers to port or allow-list so the
  warning stays out of `--warnings-as-errors` runs: `modules/ls`,
  `tests/system/fixtures/dir_root_escape.velo`,
  `tests/rss/stdout_redirect_fds.velo`, `tests/rss/stdin_redirect.velo`,
  `tests/unit/test_pathlang_dir.c` (DEC-FILE-23).
- `IoError`'s two fields and `case IoError(path, code)` keep working; old
  `code == 1400` tests keep matching "other open failure" only (release note).

## 5. Decisions for the user

Each: options, **recommendation**, reason. Every name is checked against
docs/lang/naming.md (R3 snake_case, R4 ALL_CAPS members, R6 kwargs, R7
pairs, R9 modules, R11 free functions) and the method-only list
(naming.md:212). The R3 rule applied throughout: a one-to-one wrapper of a
POSIX call keeps its borrowed spelling (`stat`, `rename`, `chmod`,
`readlink`); a velo-shaped operation spells its words out
(`make_dir(parents=)`, `remove_file`, `list_dir`).

- **DEC-FILE-1 — the module.** (a) new `fs`; (b) grow `path`; (c) `os`
  (#82); (d) `file`. **(a) `fs`**: one home for everything non-lexical (Rust,
  Go, Zig); `path`'s header promises it does not touch disk beyond its
  queries; `os` would mix process/env into it (Python's grab bag, and #82 is
  a different module); `file` reads as the type. R9: lowercase single word;
  `fs` is an R3 borrow (Rust's `std::fs`, Node's `fs`), not a coined
  abbreviation.
- **DEC-FILE-2 — the path argument.** (a) `str`; (b) `path.Path`; (c) a
  `Dir` handle first (Zig). **(a)**: it is what `open` takes, a `Path` is one
  `str(p)` away, and module tasks have no type overloading. (c) is kept open
  as #18's destination: `fs.open_dir(p) -> Dir` can add `Dir`-relative twins
  later without renaming anything here.
- **DEC-FILE-3 — handle operations.** (a) free functions in `fs`
  (`fs.seek(f, n)`); (b) new GLOBAL builtins (`seek(f, n)`); (c) `File`
  methods (`f.seek(n)`, changes R11). **(a)**: R11 stands, the global
  namespace does not grow, and a registry row is one implementation for both
  backends where a builtin needs a checker arm, an opcode and a gate+emitter
  pair. (c) is the better long-run shape, but R11 says rename once, when
  `File` and `Socket` move together. Cost of (a): see 4.1(5) (a new
  File-then-int arg kind, proven in F2).
- **DEC-FILE-4 — `"x"` mode.** Ship / not. **Ship**: exclusive create is the
  safe primitive behind #1358, lock files and temp files; R6 already holds
  mode strings as the frozen vocabulary, `"x"` is Python's spelling.
- **DEC-FILE-5 — the permission keyword.** (a) `perm=`; (b) `mode=` (#1358's
  working name); (c) a `@flags enum Perm`. **(a)**: the second positional is
  already called the mode (`"w"`), so `mode=` would name two things; an int
  takes `0o600` as everyone writes it, while an enum spells nine members to
  say the same. Windows: read-only bit only (4.2).
- **DEC-FILE-6 — a literal bad mode.** (a) compile error; (b) keep the
  fault. **(a)**: a literal is known; the computed case keeps the fault.
- **DEC-FILE-7 — seek's shape.** (a) absolute `seek(f, pos)` + `tell(f)`;
  (b) a `Whence` enum third argument; (c) Python's int whence. **(a)**: the
  other two forms are one addition away, (c) is an int code (#1133's
  complaint), and absolute offsets are what #1356 asks for.
- **DEC-FILE-8 — EOF on a regular file.** (a) not sticky (re-read sees
  appended data); (b) sticky as today. **(a)**: it is what makes following a
  file possible, POSIX and Python behave so; pipes/stdin stay sticky.
- **DEC-FILE-9 — read-write handles.** RULED (b): section 7.2. `"r+"`/`"w+"`, `read_at`/`write_at`:
  (a) defer; (b) ship now. **(a)**: `File` holds separate reader and writer
  states (`file.h:44-56`); a read-write File is a real change with no
  consumer yet. `seek` + `read(f, n)` covers `read_at`.
- **DEC-FILE-10 — write errors (#1006).** Today writes are unbuffered and
  fault at once; a close error is dropped; nothing syncs. (a) latch on an
  `open`ed File, report at `sync`/`close_checked`, fault at `close`/`with`
  if unconsumed, log if released unclosed (4.3); (b) `write -> int !
  IoError` (breaks every bare `write`, section 1.3); (c) keep the immediate
  fault and only add `sync`/`close_checked`. **(a)**: scripts keep dying
  loudly, careful programs (`edit`) get a value, no type changes; it is
  Go's `bufio` sticky error and C's `ferror` with a loud default. (c) is the
  cheap fallback: it fixes the dropped close error and durability, not
  #1006's lost buffer.
- **DEC-FILE-11 — names `sync`, `close_checked`.** Alternatives `fsync`
  (the C borrow), `flush` (nothing to flush: writes are unbuffered),
  `close(f, checked=True)` (a keyword on a builtin that changes its result
  type). **`sync` and `close_checked`**: `sync` reads in Rust's `sync_all`
  sense; `close_checked` names the one difference from `close`.
- **DEC-FILE-12 — one-shot names.** (a) `read_file write_file
  append_file`; (b) `read_text write_text` (pathlib); (c) `slurp`/`spit`.
  **(a)**: `str` is bytes, so "text" would mislead; the noun says what is
  read.
- **DEC-FILE-13 — `write_file` atomic by default.** (a) `atomic=True`
  default; (b) `False` default; (c) a separate `replace_file`. **(a)**: the
  safe default for the common case (saving data); the rare FIFO/device/
  hardlink writer opts out.
- **DEC-FILE-14 — error kinds.** (a) distinct codes + `enum ErrorKind` +
  `fs.error_kind(e)`; (b) a third `IoError` field `kind` (breaks every
  two-field pattern, probe p1); (c) keep 1400. **(a)**. Member names as
  listed in 4.5 (Rust's `ErrorKind` vocabulary, ALL_CAPS); `SANDBOX` is the
  `--file-root` refusal (1402), kept apart from the OS's `PERMISSION`.
- **DEC-FILE-15 — metadata names.** `stat`, `stat_file`, `struct Stat`
  (`type size modified_ns perm`; the field `type` is `kind` by
  DEC-FILE-46), `enum FileType` (`FILE DIR SYMLINK
  OTHER`), `follow=`. Alternatives: `metadata`/`Metadata` (Rust),
  `info`/`FileInfo` (Go), `lstat` as its own name, `Kind` (collides with
  `argparse.Kind`, argparse.velo:83, in a program importing both).
  **As listed**: `stat` is the universal borrow (R3), `FileType` is Rust's,
  `follow=False` saves a second name.
- **DEC-FILE-16 — the time representation.** (a) `modified_ns: int`; (b)
  `modified: DateTime` (imports `datetime` into `fs`); (c) float seconds.
  **(a)**: exact, no module dependency,
  `datetime.fromtimestamp_us(st.modified_ns // 1000)` is one call away
  (datetime.velo:393); a float loses nanoseconds.
- **DEC-FILE-17 — directory names and order.** `list_dir`, `make_dir`
  (`parents=`), `remove_dir`, `struct Entry` (`name kind`), sorted.
  Alternatives `listdir mkdir rmdir makedirs` (Python/C borrows), `read_dir`
  (Rust). **As listed**, spelled out to pair with `remove_file`/`copy_file`;
  sorted because unsorted order differs per filesystem and per platform and
  every caller re-sorts.
- **DEC-FILE-18 — mutation names.** `rename`, `remove_file`, `copy_file`,
  `chmod`, `readlink`. `remove` is a METHOD-ONLY name (naming.md:212), so the
  bare word is out; `copy_file` pairs with `remove_file` (a free `copy`
  would be legal under R91, but reads as the value copy). `chmod` and
  `readlink` are R3 borrows of one-to-one POSIX calls (pathlib spells
  `readlink` too, the `is_symlink` precedent); the alternatives
  `set_perm` (an R7 setter needing a `perm(p)` getter beside it) and
  `read_link` (#1386's working name) are the spelled-out forms.
- **DEC-FILE-19 — recursive operations** (RULED (b): section 7.4) `remove_tree`, `walk`, `glob`. (a)
  defer past F4; (b) ship with F4. **(a)**: `remove_tree` needs the
  no-symlink-following, beneath-the-root walk done right (`unlinkat` under a
  dirfd), which deserves its own review; `walk` waits on a consumer.
- **DEC-FILE-20 — temp names and the sandbox.** `temp_dir`,
  `make_temp_dir(prefix=)`, `make_temp_file(prefix=)` returning a path;
  refused under a root unless the temp dir is inside it. Alternatives: a
  `with fs.temp_dir() as d:` auto-removing scope (needs `remove_tree`);
  returning a `File`. **As listed**: a path composes with `open`, and the
  auto-remove scope follows DEC-FILE-19.
- **DEC-FILE-21 — `disk_free(p) -> int` (bytes available to the caller).**
  #1386's working name; alternative `free_space`. **`disk_free`**.
- **DEC-FILE-22 — `path` gaps for 0.1.4.** `path.home() -> str`,
  `path.absolute(p) -> Path` (lexical, against the process cwd),
  `path.resolve(p) -> Path ! IoError` (realpath; touches disk, so it may
  belong in `fs`), `path.relative_to(p, base) -> Path ! ValueError`.
  **Ship `home` and `absolute` in `path`; `resolve` as `fs.resolve`**
  (it reads the disk); `relative_to` when a consumer appears. Under an
  active `--file-root` an absolute path is refused (1402), so `absolute`'s
  result is only useful outside a root; documented.
- **DEC-FILE-23 — compatibility.** Builtins unchanged; `path` predicates
  kept; `path.dir_*` deprecated with a warning until 0.2.0 once
  `fs.list_dir` lands. **As stated.**
- **DEC-FILE-24 — parking.** RULED (b): section 7.1. (a) synchronous v1, documented; (b) offload
  now. **(a)**: regular-file reads already block the thread on every
  platform; an offload is a runtime project (#1148).
- **DEC-FILE-25 — Windows wide paths.** (a) a slice converting every entry
  point, and the sandbox's canonicalise/prefix check with it (4.6), to
  UTF-16 + `\\?\`; (b) leave ANSI. **(a)**, after F4 so the new
  calls are converted with the old.
- **DEC-FILE-26 — locking and mmap.** RULED (b): sections 7.5, 7.6. **Defer both**: locking has no
  consumer (the ladder's locks are shell), and mmap needs #123's buffer type
  to be anything but a copy.
- **DEC-FILE-27 — `bytes` twins** (`read_file_bytes`, `read_bytes(f, n)`).
  **Defer to #123**: `str` already carries any byte; R95 reserves
  `read_bytes`.

## 6. Slice plan (SUPERSEDED by section 7.7)

| Slice | Content | Closes | Fits 0.1.4 |
|---|---|---|---|
| F1 | `open(..., "x")`, `perm=`, compile-time literal mode check; both backends; core `file.c` both arms; codegen-parity rows (relative paths) | #1358 | yes (small) |
| F2 | found `fs` (DEC-FILE-1); prove the File-then-int module row on both backends; `seek`, `tell`; non-sticky regular-file EOF; README tail idiom; the loop board's skip loop can move to it | #1356 | yes |
| F3 | distinct `IoError` codes, `ErrorKind`, `error_kind`; README error table | part of #1133 | yes if time |
| F4 | `stat`, `stat_file`, `Stat`, `FileType`; `list_dir` (no cap), `make_dir`, `remove_dir`, `rename`, `remove_file`, `copy_file` | #1386 cap; unblocks #1122 | 0.1.5 |
| F5 | `read_file`, `write_file` (atomic), `append_file`, `sync`, `close_checked`, the latched write error | #1006 | 0.1.5 |
| F6 | `temp_dir`, `make_temp_dir`, `make_temp_file`, `disk_free`, `readlink`, `chmod`, `fs.resolve`, `path.home`, `path.absolute` | #1386 | 0.1.5 |
| F7 | Windows UTF-16 + long paths for every entry point and the sandbox check | | 0.1.5 |
| F8 | `path.dir_*` deprecation warning; `modules/ls` on `list_dir` | | after F4 |
| later | `remove_tree`, `walk`, `glob`, `follow`, read-write handles, locking, mmap, bytes twins, offload | #123, #1148 | |

Each slice: both backends, a codegen-parity case per new call (relative
paths, cleaned up in the case), a `--file-root` escape row per new entry
point, a wine run (nightly) for the Windows arm, NEWS, README, naming.md
rows for the ruled names, and a `tools/check_spdx.areas` runtime row for
each new `src/velo/lang/` or `include/velo/lang/` file.

## 7. Addendum: the four (b) rulings (DEC-FILE-9, -19, -24, -26)

The user ruled these four (b) on 2026-11-26. This section designs them and
asks the new questions as DEC-FILE-28..40. Names follow section 5's R3 rule.
RULED 2026-11-26: DEC-FILE-28..40 as recommended, except DEC-FILE-33, which
adds `"a+"` (7.2). So 0.1.4 is F1, F2, F3 and RW (DEC-FILE-40 (a)).

### 7.1 How a file operation parks (DEC-FILE-24 (b))

**The problem.** A regular file is always "ready" (docs/io-multiplexing.md,
*Behaviour notes*): `poll` reports it readable at once and `read` never says
`EAGAIN`, so the readiness park every socket and pipe uses cannot wait on
one. A slow disk, an NFS server or an `fsync` holds the scheduler thread,
and every task on it waits too. Parking a file operation therefore needs a
COMPLETION wait: something else does the blocking call and wakes the task.

**The mechanism (DEC-FILE-28).** A bounded pool of helper threads in
`velo_core` runs each blocking call as a JOB; the task parks on a
`velo_future_t` the job fulfils. Everything after the submit is machinery
that already exists:

- `velo_future_await` registers in the scheduler's future-waiter registry,
  which is in the cancel set and the finalizer set (`velo_task_apply_signal`,
  `velo_scheduler_future_fini`), so this adds NO new per-task registration.
- A producer that is not a scheduler already wakes the awaiter's home
  (`future_wake_remote`, `src/velo/core/future.c`: stamp, broadcast the work
  cond, signal the wakeup self-pipe, notify a termination-group park).
- A parked future is a cancel position on both backends.
- The precedent is name resolution (`include/velo/connect.h`): a bounded
  helper pool for a call with no non-blocking form. That pool wakes through a
  socket pair per job, which on Windows is a TCP connection and a port in
  `TIME_WAIT`, so a per-read pair is out; the future's remote wake is free.

A job owns everything it touches: a duplicate reference on the File's
descriptor (a `close` of the File while a job holds it defers the `close(2)`
to the job's end), its argument strings, its result buffer. A cancelled task
ABANDONS its job (DEC-FILE-31): the job runs to its end on the helper,
fulfils a future nobody awaits and frees itself. Helpers are started lazily
at the first job and are detached like the resolver's, so a hung NFS read
holds up neither a cancelled task nor process exit.

Per platform:

| Platform | v1 arm | Why not the native async API |
|---|---|---|
| Linux | pool; a read first tries `preadv2(..., RWF_NOWAIT)` inline and hops only on `EAGAIN` (DEC-FILE-30) | io_uring (#1148) is the later arm behind the same job interface: it lacks some calls on older kernels, is often disabled by seccomp in containers, and a pool is needed beside it anyway |
| macOS | pool | no io_uring; kqueue reports a regular file always ready; POSIX AIO is signal-driven and covers read/write only |
| Windows | pool over the CRT descriptors | overlapped I/O + IOCP needs `FILE_FLAG_OVERLAPPED` handles the CRT cannot open, is a second wait mechanism beside `WSAPoll` (the reason `connect.h` declined ConnectEx), and metadata calls (`CreateFileW`, `MoveFileExW`, `FindFirstFileW`) have no overlapped form |

**Which programs park (DEC-FILE-29).** A park is not free: a helper holding
a park it never takes cost its caller 286 ns a call against an inlined
call, every transitive caller becomes a state machine, and making `print`
always a park lost 822 of 3821 native programs (docs/task-stdio-design.md,
*The choice*). And a park only helps when another task can run. So the
pipe-latch precedent applies: ONE program-wide predicate, decided in the
front end, read by both backends and by the plans
(`velo_lang_program_file_parks`, beside `velo_lang_program_pipe_latched`):
the program names `spawn`, `pipe`, a `parallel for`, a nursery or a
`with Domain()`. Under it every File operation at a park site parks
(DEC-FILE-43, ruled (a)); without it every one runs in place exactly as
today.

**Park sites (DEC-FILE-43).** The latch alone would make every File
operation a park, and measured on the whole decline census (examples,
apps, modules and every lang case) that costs 202 native programs (233
declines become 435) in the crude form that parks `print` too. So the
parking set is ONE front-end table of FILE PARK SITES (the
exit/fault-plan shape): both backends and the cancel/wait plans read it,
and the native gate asks it. A site is a statement-shaped File operation
in a position that can park: `x = read(f)` / `readline` / `lines` (or the
bare call) with `f` a plain name, `write(f, s)` or `print(..., file=f)`
(no `flush=`) as a statement with no nested park, or `for line in f` whose
body keeps `f`, or such a read inside a statement's expression in THE
NESTED READ SHAPE (P1e: the one read of the expression, every other operand
on its way a literal or a name, reached through calls, members, subscripts
and operators other than `and`/`or`; natively the park hoist binds it to a
temp first; never as a whole `return`/`if`/`match` head, which the hoist
keeps as the root); in a task
that already suspends or is only ever spawned,
so no new parking callee appears; in the task's body, its `if`/`while`/
`for` blocks, its bare blocks (the `with <file>`, loop-`else` and
unpacking desugars) and `match` arms (P1d), never in a `defer`, lambda,
generator, `select` or `with Domain()` body. Everywhere else both backends
run the operation in place, as today, so the VM and native agree. P1d and
P1e widen the site set step by step (P1e: the park hoist), each widening
census-checked with no native
regression. A plain `print` to stdout, even one `set_stdout` redirected to
a file, keeps the pipe-latch rule (DEC-FILE-42, ruled (a)): under the file
latch only a File's own operations park. Built so (P1d): natively the
unit's one print helper takes a `velo__park` flag (only in a unit with
sites), so a site's `file=` line stages for the site's drain and every
other print writes in place; the VM flags the site's `PRINT`.

**The cost for a program that never spawns: nothing.** It is unlatched, so
its code is today's code to the instruction, and no helper thread is ever
created. A latched program that does no file I/O starts no helper either.
A latched program pays one thread hop per offloaded call (a few µs, against
~1 µs for a page-cache read in place); the `RWF_NOWAIT` fast path keeps the
common cached read on Linux in place.

**Native limits to lift in P1.** Under the pipe latch a File read parks
natively only bound whole (`x = readline(f)`) or discarded; `for line in f`,
`print(readline(f))` and a read in a condition decline
(docs/task-stdio-design.md, *Limits*). The file latch is far wider than
`pipe`, so those shapes must lower before it ships: P1 widens the park hoist
(`codegen_park_hoist*`) to bind such a read to a temp, and P1's gate is a
census: `examples_lower_natively` and the codegen corpus may lose no program.
Built so (P1e): a read inside a statement's expression is stamped a site
only in THE NESTED READ SHAPE (`nested_read_shape`, file_park_plan.c), a
strict subset of what the park hoist orders without a refusal, so a stamped
read is always hoisted; `ph_is_park_call` counts a stamped read as a
parking call, and the hoist binds it to a temp whose LET is the site
natively, while the VM parks at the read where it is. Any other read in an
expression (two in one expression, one beside a list literal or a
keyword's second busy operand, in a ternary arm or after `and`/`or`) is
not stamped and runs in place on both backends, and its program lowers as
before.

**One parking row kind, not one per call.** Today a parking `@native` row
is BESPOKE on both backends (`velo_nat_park_t`: five TLS kinds, each with its
own VM opcode arm and native state machine, `include/velo/lang/native.h`).
Twenty `fs` calls cannot each be bespoke. P1 adds ONE kind,
`VELO_NAT_PARK_OFFLOAD`: the row's C function is the job body; the VM
compiles one generic submit-await-collect sequence and the native backend
one generic park state (submit, await the future, collect the result as the
row's declared return). Unlatched, the same body is called in place. The
`fs` wrappers stay velo; a wrapper over an offload row is a parking callee,
which natively makes it its own task (the established parking-callee
shape), only in latched programs.

Built so (P1c): the row carries a `velo_lang_offload_ops_t` (native.h):
`prepare` on the task's thread checks the call as the in-place row does and
copies it (a duplicate descriptor, the str's bytes) into a context, and may
answer it there; `body` runs on a helper over the context alone; `finish`
turns the context into the row's result; `free` releases it. The task
holds one slot (`velo/lang/cgoffload.h`): natively a struct member begun at
the site's label, parked on while the job runs, read through `finish`
substituted for the call, and ended (its terminate abandons it); on the VM
the CALL_NATIVE flagged `VELO_INSTR_FILE_PARK` does the same and re-runs on
the wake. A row may name a holder (`hold`): `read_at`/`write_at`'s File
holds the job from its submit (`at_job`), so a job a cancel abandoned is
settled by the File's next operation, as a P1b site's job is, and a
cancelled `write_at` never lands after a later write. `read_at` settles
first too. The site rule
(DEC-FILE-43 (a)) holds: the row's call is a site in a task's
statement positions, and the wrapper holding it parks only when every call
of the wrapper is spawned or sits in an eligible task's statement that can
park on it (`x = fs.read_at(...)`, with or without `!`, a bare call, a
`match` subject); otherwise the wrapper runs in place, so no new parking
callee appears and the decline census stays at its count. Windows runs a
positional body in place (its CRT positional call moves the shared offset
for a moment, which an abandoned job could do under the task's next call).
Under the pipe latch no site is stamped and an offload row runs in place.

Built so (P1f): `open` is a site as the right side of a `let` or a plain
assignment, with or without a postfix `!`, when its mode and `perm=` are
literals the checker read (so the prepare never refuses one) and its path
is quiet; a computed mode or perm opens in place. The builtin's registry row
carries offload ops (`velo_lang_open_call_t`, `velo/lang/file.h`): the
prepare (`velo_lang_file_open_call_create`, one copy both backends call)
reads the mode and perm and copies the path, the body runs `velo_lang_file_open_as` on a File
of the call's own on a helper (through `velo_file_root_open`, so the
`--file-root` sandbox holds), and the finish mints a File in the task's
pool and moves the descriptor and buffers into it; a failed open mints
nothing. The VM's builtin `CALL_NATIVE` is emitted through `emit_park`, so
the site flag and the cancel chain key it as for an offload row; natively
the statement is an IO park (classified ahead of the `!` root) whose
finish is the per-program `velo_cgopen_finish_eu`, beside `velo_cgopen_eu`
and only in a program with an `open` site. A cancelled open is abandoned
(DEC-FILE-31): it still runs, so `"w"`/`"x"` may have created or truncated
the file, and the job's free closes the descriptor. A cancelled `open` is
not ordered before what follows (no File exists yet to hold its job, as one
holds a positional call's): a `"w"` open may truncate the file after the
task's defer or a later open of the same path has written it.

**What never parks:** `seek`, `tell` (offset arithmetic, no I/O), a write
to a File's pending buffer (it parks at the drain, as today), a mapped read
(7.6: a page fault blocks the thread, which is what a mapping is), and a
`defer` body or generator body, which cannot park (they run the operation in
place, as a print there does today).

- **DEC-FILE-28 — the offload mechanism.** (a) a helper pool + future park,
  every platform, io_uring later behind the job interface; (b) io_uring on
  Linux now plus the pool elsewhere; (c) Windows overlapped + IOCP.
  **(a)**: one mechanism on three platforms, no new registration kind, the
  resolver precedent; (b) and (c) each add a second wait mechanism.
- **DEC-FILE-29 — which programs park.** (a) the concurrency latch above;
  (b) every program (measure first: the print spike lost 21 %); (c) an
  opt-in per call. **(a)**: a park helps only beside another task, and the
  latch keeps an unlatched program's code unchanged.
- **DEC-FILE-30 — per-call offload policy.** (a) every blocking call hops,
  except a Linux read that `RWF_NOWAIT` answers in place; (b) every call
  hops; (c) hop only above a size threshold. **(a)**: (b) taxes the
  page-cache hit with a hop, (c) cannot know whether a small read blocks.
- **DEC-FILE-31 — a cancelled in-flight call.** (a) abandon: the job
  finishes on the helper and its result is dropped; a cancelled `write`,
  `rename` or `remove_file` MAY have happened (documented); (b) the cancel
  waits for the job. **(a)**: the resolver's rule; (b) makes a hung NFS
  call unbounded for a deadline. The ownership handshake that makes (a)
  safe: the job record (which embeds or owns its future, arguments and
  result) is refcounted with TWO references, the task's and the helper's.
  The helper fulfils the future, then drops its reference; the task reads
  the result after its wake, then drops its own; an abandon drops the
  task's reference without reading. Whichever drop is last frees the
  record, so neither a live awaiter nor a finishing helper can touch freed
  memory (`future_resolve` publishes, then wakes the home, which polls the
  future later on its own thread).
- **DEC-FILE-32 — the pool's size.** (a) lazily started, at most
  `min(8, max(2, nproc))` helpers, `VELO_FILE_HELPERS` (a whole number) to
  override for tests and odd disks, no CLI flag; (b) a `--file-helpers` flag
  too; (c) unbounded. **(a)**: a bound keeps a stuck disk from spawning
  threads without end; a flag can follow a consumer.
- **DEC-FILE-44 — `VELO_FILE_NOWAIT`.** (a) a documented setting beside
  `VELO_FILE_HELPERS`: `VELO_FILE_NOWAIT=0` turns the Linux cached-read fast
  path off, so every read at a site hops (for a file system whose
  `RWF_NOWAIT` misbehaves); (b) an undocumented test seam. **RULED (a)**
  (user 2026-11-27). `VELO_OFFLOAD_TEST_DELAY_MS` stays a test seam.

### 7.2 Read-write handles and positional I/O (DEC-FILE-9 (b))

```python
f = open("index.db", "r+") !
hdr = fs.read_at(f, 0, 64) !
fs.write_at(f, 4096, page) !
```

- **Modes (DEC-FILE-33):** `"r+"` (read-write, must exist, no truncate),
  `"w+"` (read-write, create or truncate), `"x+"` (read-write, exclusive
  create, `perm=` as `"x"`), `"a+"` (RULED: read anywhere, every write
  appends; create or open, no truncate). On `"a+"` the offset is the
  READ position: `fs.seek` moves it (where on `"a"`, write-only, a seek
  faults), every `write` lands at the end whatever the offset says, and
  `fs.write_at` faults as on `"a"` (DEC-FILE-34), while `fs.read_at` works.
- **The File.** `struct velo_lang_file` holds a reader and a writer beside
  `write_mode` (`include/velo/lang/file.h`); a read-write File uses both over
  ONE descriptor. Writes are unbuffered (section 1.1), so only the reader's
  read-ahead can disagree with the descriptor's offset: before a `write` the
  File seeks the descriptor back by the unread buffered bytes and drops the
  buffer, so a read after a write sees the write and a write lands where the
  reads stopped (C's "seek between read and write" rule, done for the
  program). `fs.seek` applies to both halves.
- **`fs.read_at(f: File, pos: int, n: int) -> str ! IoError`**: up to `n`
  bytes from `pos` (`pread`), `""` at or past the end; does NOT move the
  File's offset or touch its read buffer. `n <= 0` or `pos < 0` faults (R95's
  rule for `read(f, n)`); a write-only File faults like `read` does.
- **`fs.write_at(f: File, pos: int, data: str) -> None ! IoError`**: all of
  `data` at `pos` (`pwrite` in a loop); does not move the offset; on a
  read-write File it first gives back the read-ahead, as a `write` does
  (built so; simpler than an overlap test). On an `"a"` or `"a+"` File
  it FAULTS
  (Linux `pwrite` on `O_APPEND` appends whatever `pos` says), as `seek` does.
  On a read-only File it faults. Result `None`: a short write is retried, and
  a failure is the `IoError`, so a count would always equal `len(data)`.
- Windows has no `pread`/`pwrite`: the call saves the offset with
  `_telli64`, moves it with `_lseeki64`, does the CRT `_read`/`_write` and
  puts the offset back (built so: one path for the CRT descriptor, no
  handle-level `OVERLAPPED`). A File belongs to one task, so nothing
  observes the moment between.
- **DEC-FILE-33 — read-write modes.** (a) `"r+" "w+" "x+"`; (b) `"r+"`
  only; (c) all four incl. `"a+"`. Recommended (a); RULED all four, `"a+"`
  included (user 2026-11-26).
- **DEC-FILE-34 — positional names and shapes.** `read_at(f, pos, n)`,
  `write_at(f, pos, data) -> None` (Go's `ReadAt`/`WriteAt`; argument order
  File, position, then the payload, as `seek(f, pos)`). Alternatives
  `pread`/`pwrite` (the C borrows; R3 allows them, but `_at` reads as the
  operation, not the syscall), and `write_at -> int`. **As listed.**

### 7.3 What parks, call by call

Under the latch (7.1), each of these offloads; `seek`/`tell` never do.

| Call | Parks on |
|---|---|
| `open` (every mode) | the `open`/`openat2` |
| `read(f)`, `read(f, n)`, `readline`, `lines`, `for line in f` on a regular file | the buffer refill (`RWF_NOWAIT` first on Linux) |
| `write`, `print(file=f)` to a regular file | the drain |
| `close` | no: it defers the descriptor's close to a running job, never waits |
| `fs.read_at`, `fs.write_at`, `fs.sync`, `fs.close_checked`, `fs.stat*`, `fs.read_file`, `fs.write_file`, `fs.append_file`, `fs.copy_file`, `fs.list_dir`, `fs.make_dir`, `fs.remove_*`, `fs.rename`, `fs.chmod`, `fs.readlink`, `fs.make_temp_*`, `fs.disk_free`, `fs.resolve`, `fs.walk`, `fs.glob`, `fs.remove_tree` | the whole call as one job |
| `fs.lock` | a timer between `try` attempts (7.5), never a helper |
| a pipe, socket or terminal File | the readiness park, as today (the pipe latch is unchanged) |

A whole-tree call (`walk`, `glob`, `remove_tree`, `copy_file`) is ONE job,
so a cancel abandons it between two system calls, not mid-tree, and the job
stops at its next step when it sees the abandon flag.

### 7.4 `remove_tree`, `walk`, `glob` (DEC-FILE-19 (b))

```python
fs.remove_tree("build/out") !
for e in fs.walk("src") !: print(e.name)      # "lang/parser.c", ...
for p in fs.glob("tests/**/*.velo") !: run(p)
```

- **`fs.remove_tree(p: str) -> None ! IoError`**: removes the directory `p`
  and everything beneath it. It NEVER follows a symlink: a link inside the
  tree is removed as a link, its target untouched. The walk is the
  descriptor walk section 4.1(6) prescribes (`openat(..., O_DIRECTORY |
  O_NOFOLLOW)` beneath the parent's descriptor, `unlinkat` on each leaf,
  `unlinkat(AT_REMOVEDIR)` on the way out), so a directory swapped for a
  symlink mid-walk is not followed (the CVE-2022-21658 class Rust's
  `remove_dir_all` fixed). `p` itself a symlink or a file: `IoError` kind
  `NOT_DIR` (use `remove_file`); missing: `NOT_FOUND`. The first failure
  stops it and answers; what was removed stays removed. Windows: the same
  walk over `FindFirstFileW` + `DeleteFileW`/`RemoveDirectoryW`, a junction
  or a symlink removed as a reparse point and never entered, and a read-only
  file's attribute cleared before its delete (a git checkout's object files
  are read-only there).
- **`fs.walk(p: str) -> List[Entry] ! IoError`**: every entry beneath `p`,
  pre-order (a directory before its contents), sorted by name bytes within
  each directory, so the order is the same everywhere. `Entry` is section
  4.5's (`name type`) with `name` the path RELATIVE to `p`, joined by `/` on
  every platform (Windows accepts `/`; one spelling keeps `glob` patterns
  and test output portable). A symlink is listed as `SYMLINK` and never
  entered. A directory that cannot be read fails the walk (no silent holes);
  a caller that wants the rest walks with `list_dir` itself.
- **`fs.glob(pattern: str) -> List[str] ! IoError`**: the matching paths,
  sorted. Syntax: `*` (any run within one name), `?`, `[abc]`, `[a-z]`,
  `[!abc]`, and `**` as a whole component (zero or more directories). A `*`
  or `?` does not match a leading `.` (the shell rule; `.*` does). No brace
  expansion, no `~`. The pattern's literal leading components are the walk's
  root, so `src/**/*.c` walks only `src`. No match is an empty list, not an
  error. Symlinks are not followed by `**`.
- **`path.fullmatch(pattern: str, name: str) -> bool`** (DEC-FILE-50 (b);
  first written `path.match(name, pattern)`): the matcher alone,
  lexical, in `path` (Python's `fnmatch`, pathlib's `match`), so a program
  filters a `list_dir` or a `walk` without touching the disk again. Written
  in velo, so both backends get it for free.
- **Built so (T1).** The core seam is `velo_file_walk_rooted` and
  `velo_file_remove_tree_at` (`velo/file.h`, `file_mutate.c`): one
  iterative engine, a heap stack of directory frames, each listing sorted
  by name bytes, so depth costs heap and descriptors (one per level on
  POSIX), not the helper's stack. POSIX walks by descriptor
  (`openat(O_DIRECTORY | O_NOFOLLOW)` under the parent's, `unlinkat` on
  the way); `remove_tree` opens `p`'s parent as every mutation does and
  `walk` opens `p` as `list_dir` does (a final link followed, through the
  root's chokepoint). Windows and a World's overlay walk by path through
  the same checked calls the single-entry operations use, and a Windows
  remove that answers PERMISSION clears the read-only attribute and tries
  once more. A directory beneath the top that is a reparse point by the
  time it is listed is removed as one, never entered, but Windows keeps a
  window: a junction swapped in between that check and the
  `FindFirstFileA` is followed (the CVE-2022-21658 class POSIX's
  descriptor walk closes). A handle-relative walk
  (`FILE_FLAG_OPEN_REPARSE_POINT` opens, `FileDispositionInfoEx`) closes it
  and belongs with F7's wide calls. A removal that finds an entry already
  gone goes on; a walk does not (a vanished directory fails it, and a
  `**` glob with it). Both take a stop test asked before each step, which the
  offload body answers with `velo_offload_abandoned`, so a cancelled call
  stops at its next step. `_walk` shares `_list_dir`'s job and answer
  format; `_remove_tree` is a mutation row. `glob` is velo in `fs` over
  the ROWS `_walk`, `_list_dir` and `_stat`, not over the wrappers: a
  wrapper parks only when every caller is an eligible task (7.1 *Built so
  (P1c)*), and `glob` is called synchronously, so calling `walk` from it
  would keep `walk`, `list_dir` and `stat` in place in any program that
  globs. A pattern without `**` lists directory by directory (one job per
  directory, not one per call as 7.3 says); with `**` it is one `walk` job
  from the literal root. A missing or non-directory root or level is no
  match. A pattern ending in `/` matches directories only.
  The matcher is `path.fullmatch` (DEC-FILE-50 (b)): `glob` calls it per
  component, and with the joined rest of the pattern after a `**`; both
  sides split at the platform's separators (on Windows `\` in a pattern
  too). A trailing `**` takes zero names, so `fullmatch("src/**", "src")`
  is True although `glob("src/**")` never lists its own root. After a
  wildcard, a name without one is looked up as itself (`*/..`, `*/lib`),
  not matched against a listing.
- **DEC-FILE-50 — the matcher's name** (raised by T1, RULED (b) by the
  user 2026-12-02). DEC-FILE-37's
  `path.match(name, pattern)` cannot be declared: `match` is a hard
  keyword (the `match` statement), and `regex` already avoided it
  (`search`/`fullmatch`). (a) keep `path.match`: `match` becomes a name
  after `.`, `task` and `def`, as R10 made `error` one (the parser,
  `query.c` and velofmt; `from path import match` stays refused with a
  hint); (b) `path.fullmatch(pattern, name)`: `regex`'s name and argument
  order, whole-name semantics, one predicate vocabulary for both; (c)
  `path.glob_match(name, pattern)`. **(b)**. RULED (b).
- Lazy forms are deliberately absent: a velo generator cannot park (#568,
  docs/task-stdio-design.md *Limits*), and under DEC-FILE-24 each directory
  read is a park, so a lazy `walk` would have to run in place. The eager
  list is one job (7.3); a huge tree is a big list, documented.
- **DEC-FILE-35 — `remove_tree`.** Name: (a) `remove_tree`; (b)
  `remove_all` (Go); (c) `remove_dir_all` (Rust); (d) `rmtree` (Python).
  **(a)**, pairing with `remove_file`/`remove_dir`. Semantics as above:
  never follows a link, `NOT_DIR` for a non-directory, stops at the first
  error, Windows clears the read-only bit.
- **DEC-FILE-36 — `walk`'s shape.** (a) eager `List[Entry]`, relative
  `/`-joined names, pre-order, sorted, no link following, strict errors;
  (b) a lazy generator (cannot park); (c) a callback per entry. **(a)**.
- **DEC-FILE-37 — `glob` and the matcher.** `fs.glob(pattern)` sorted with
  the syntax above, plus `path.match(name, pattern)` (named
  `path.fullmatch(pattern, name)` by DEC-FILE-50). Alternatives: `fnmatch`
  (the C borrow) for the matcher; a leading-dot match by default (`*`
  matching `.git`). **As listed.**

### 7.5 Locking (DEC-FILE-26 (b), part 1)

```python
f = open(".board.lock", "w") !
fs.lock(f) !            # waits, parking, until no other holder
...
fs.unlock(f) !          # or close(f)
```

- **`fs.lock(f: File, shared: bool = False) -> None ! IoError`**: an
  ADVISORY lock on the whole file, exclusive unless `shared=True`; waits for
  it. **`fs.try_lock(f: File, shared: bool = False) -> bool ! IoError`**:
  `False` at once when another holder has it. **`fs.unlock(f) -> None !
  IoError`**. Closing the File releases its lock, once no in-flight job
  holds a duplicate of its descriptor (7.1): an abandoned job that is still
  running keeps the `flock` until it ends.
- A lock belongs to the OPEN File (POSIX `flock(2)`, per open file
  description), not to the process: two Files on one path in one program
  exclude each other, and closing one does not drop the other's lock (the
  `fcntl` record-lock trap, where any close drops every lock of the
  process, is avoided). macOS has `flock` too.
- Windows: `LockFileEx` is MANDATORY on the bytes it covers, which would
  make a locked file unreadable to others. So the lock covers one byte far
  past any data (offset `2^63 - 1`), which every holder agrees on and no
  read or write touches: advisory semantics, the same on both platforms.
  A non-velo program locking real byte ranges there does not see it; the
  same is true of `flock` against `fcntl` locks on POSIX. Documented.
- **The wait** is `try` + a timer park, backing off from 1 ms to 50 ms, on
  every platform: never a blocking `flock` on a helper, because N waiters
  would hold every helper and the lock's holder could then not finish the
  I/O it needs to release it (a deadlock the pool cannot see). The cost is
  fairness (no queue) and up to 50 ms of latency after a release. A cancel or
  deadline cancels the timer like any sleep. Unlatched, the wait is the same
  loop with a plain sleep.
- `fs.lock` on a File that already holds a lock converts it (shared to
  exclusive or back), as `flock` does; not atomically, documented.
- **Built so (L1).** The core is `velo_file_fd_try_lock` /
  `velo_file_fd_unlock` (`velo/file.h`, `file_mutate.c`): `flock(LOCK_NB)`
  on POSIX, `LockFileEx(LOCKFILE_FAIL_IMMEDIATELY)` on the byte at 2^63-1 on
  Windows. The rows `_try_lock(f, shared)` and `_unlock(f)` never park
  (park kind NONE): they answer 0, busy (1, below every IoError code) or
  an IoError code. `fs.lock` is velo over `_try_lock` and `sleep`, 1 ms
  doubling to 50 ms, so the wait is a timer park on both backends, latched
  or not, and a cancel ends it at the sleep. The File records the lock it
  holds (`lock_held`): a repeat of the same kind answers at once; a
  conversion unlocks before it takes the other kind on every platform
  (`LockFileEx` does not convert, and a refused BSD `flock` upgrade keeps
  the old lock), so one that finds the file busy leaves none held, and
  `unlock` always asks the system. Only a File from `open()` locks:
  `stdin()`, `stdout()`/`stderr()` and a `pipe()` end answer IoError 1400.
  Under a World a read-mode File locks the real file (a real-world effect
  the World does not journal) and a write-mode File its upper copy, which
  excludes no real holder.
- **DEC-FILE-38 — locking.** Names (a) `lock(f, shared=)`, `try_lock`,
  `unlock`; (b) Rust's five (`lock lock_shared try_lock try_lock_shared
  unlock`); (c) a `with fs.locked(f):` scope. **(a)**: one keyword halves
  the names (section 3: keywords over a builder); (c) needs a `with` form
  velo does not have for non-File values. Semantics: whole-file, advisory,
  per open File, Windows high-byte emulation, try + timer wait.

### 7.6 Memory mapping (DEC-FILE-26 (b), part 2)

The obstacle section 5 named stands: velo has no byte-view type until #123,
so any read out of a mapping is a copy into a `str`. What a mapping still
gives without #123: random access without a system call per read, and memory
shared with another process that maps the same file. So v1 makes a mapping
a property of the File, not a new value:

```python
f = open("table.bin") !
fs.map_file(f) !                      # whole file, read-only
rec = fs.read_at(f, 4096 * i, 64) !   # a memcpy out of the mapping
```

- **`fs.map_file(f: File, writable: bool = False) -> None ! IoError`**: maps
  the File's current size; `writable=True` needs a read-write File (7.2) and
  maps it SHARED, so `fs.write_at` stores into the mapping and other mappers
  see it at once; `fs.sync(f)` is then `msync` + `fsync`. **`fs.unmap(f)`**
  drops it; `close` and the File's release drop it too, so a mapping cannot
  outlive its File and needs no handle of its own.
- While mapped, `fs.read_at`/`fs.write_at` inside the mapped length copy
  to and from the mapping; past it they fall back to `pread`/`pwrite` (a file
  that grew after the map). Streaming `read`/`readline` keep the descriptor
  path, so the semantics of every call are unchanged by mapping: it is an
  accelerator, never a different answer.
- A mapped access is never a park (7.1): a page fault blocks the scheduler
  thread. Mapping a file on a slow disk is the program's choice to make.
- A file truncated by another process under a mapping raises `SIGBUS` on
  POSIX when touched. The copy runs behind a guard that turns that into an
  `IoError` (kind `OTHER`) rather than a crash; Windows raises an
  `EXCEPTION_IN_PAGE_ERROR`, caught the same way, but through a vectored
  exception handler, since MinGW gcc has no `__try`/`__except`. A
  process-wide `SIGBUS` handler also collides with an embedder's own. If
  the guard proves too costly to make thread-safe (a per-thread
  `sigsetjmp` in the copy) or cannot coexist with an embedder's handler,
  M1 says so and the fallback is a documented fault.
- Windows: `CreateFileMappingW` + `MapViewOfFile` over the descriptor's
  handle; an empty file cannot be mapped there, so a size-0 map is a no-op
  on both platforms.
- When #123 lands, `fs.map_bytes(f) -> <its view type>` adds the zero-copy
  read without changing these names.
- **Designed so (M1)** (built as designed). The core is `velo_file_map` / `velo_file_unmap` /
  `velo_file_map_copy` (`velo/file.h`, a new `file_map.c`):
  - **Map.** POSIX `mmap(MAP_SHARED)`, `PROT_READ` (+ `PROT_WRITE` when
    writable) over the descriptor's size at the call; Windows
    `CreateFileMappingW` + `MapViewOfFile` over its handle, the mapping
    handle closed at once (the view keeps it). A size of 0 maps nothing
    and is no error. The File records `map_base`, `map_len`,
    `map_writable`; `map_file` on a mapped File unmaps first, so it also
    picks up a new size. Only a File from `open()` maps (IoError 1400 as
    `lock`); the system answers a mode it cannot map (a `"w"` File: no
    read access).
  - **Use.** `read_at`/`write_at` take the mapping only when the WHOLE
    range lies inside `map_len` (a write only when `map_writable`),
    after the same refusals as ever (closed, negative, append, the
    read-ahead given back), on the task's own thread, done at once, at a
    park site too (it never reaches the offload pool). A range that
    straddles or passes the end takes the descriptor path whole.
    `fs.sync` of a writable mapping asks `msync(MS_ASYNC)` /
    `FlushViewOfFile` on the task's thread, then the offloaded `fsync` /
    `FlushFileBuffers` as before (Linux's `fsync` writes a shared
    mapping's pages; `MS_ASYNC` asks the rest, and macOS's durability by
    this route is for the Mac nightly to confirm). Windows keeps a view
    and `ReadFile`/`WriteFile` coherent for local files only.
  - **Drop.** `unmap`, `close` and the File's free unmap. No offload job
    ever reads the mapping, so no unmap can race one.
  - **The guard (POSIX).** One process-wide `SIGBUS` handler, installed
    by the first `map_file` (`pthread_once`), `SA_SIGINFO | SA_NODEFER`
    (so a `siglongjmp` out of it leaves `SIGBUS` unblocked) and
    `SA_ONSTACK`, the previous action saved. A process-wide count of armed
    copies lets a `SIGBUS` while none is armed skip the thread-local (whose
    first use on a thread may allocate on macOS). Per thread (`VELO_THREAD_LOCAL`) a guard record: a
    `sigjmp_buf`, the mapped range, an armed flag. `velo_file_map_copy`
    does `sigsetjmp(jb, 0)` (no mask save: no system call), arms, copies,
    disarms. macOS saves the mask (`sigsetjmp(jb, 1)`, one system call):
    XNU marks a thread as on its alternate stack until `sigreturn`, and
    only a `siglongjmp` that restores the signal state clears the mark;
    left set, the thread's next `sigaltstack` (ASan's at thread exit)
    fails with `EPERM` (#1794). The handler jumps back only when the
    faulting thread is armed AND `si_addr` lies in its range AND the
    signal is a fault, not one a program sent (`SI_USER`, `SI_QUEUE`,
    `SI_TKILL`, whose `si_addr` is no address; macOS sends `kill`/`raise`
    with the fault's `si_code` 1 and `si_pid` 0, so there a NULL `si_addr`
    is the sent test: a fault inside a mapping always names its non-NULL
    address; a hardware `SIGBUS` at address 0 under a previous `SIG_IGN`
    would then fault again forever instead of dying); every other `SIGBUS`
    goes to the saved action, its `SA_RESETHAND` honoured. `SIG_DFL` is restored, then a
    sent signal is raised again and a fault returned to, so the
    instruction faults again: either way the process dies as it would
    have. `SIG_IGN` ignores a sent signal and dies on a fault, as the
    kernel does for an ignored hardware `SIGBUS`. The
    copy then unblocks `SIGBUS` (a sanitizer that runs our handler from
    its own may have left it blocked; this costs nothing on the fast path)
    and answers IoError 1400 (kind OTHER). The fault arrives only past
    the last page the file keeps: inside it the lost bytes read as
    zeros (and a write there is lost), a page being 4 KiB on x86-64 Linux
    and 16 KiB on Apple silicon (measured, #1794). A writable mapping of a
    sparse file on a full disk faults the same way, so a mapped `write_at`
    answers 1400 where the descriptor path answers NO_SPACE. Cost: a
    `sigsetjmp` without a mask (macOS: with one, a system call), four
    thread-local stores and two atomic adds per mapped call. An
    embedder that installs its own `SIGBUS` handler after the first map
    must chain to the one it replaces, as with any handler; documented in
    `file.h`.
  - **Windows needs no guard.** A file with a mapped view cannot be
    truncated (`SetEndOfFile` answers `ERROR_USER_MAPPED_FILE`), so the
    truncation fault cannot happen; an in-page I/O error (a failing disk,
    a lost network share) stays the process fault it is for any mapped
    program. MinGW has no `__try`, and a vectored handler cannot resume
    the copy without a non-local jump out of the dispatcher, so this is
    the documented fallback section 7.6 allowed for.
  - **Lang.** Rows `_map_file(f, writable)` and `_unmap(f)`, park kind
    NONE (a mapping is set up, not read), answering 0, an IoError code or
    a closed-File fault like `_try_lock`; `fs.map_file` and `fs.unmap`
    are velo over them. Naming R191.
- **DEC-FILE-39 — the mapping's shape.** (a) a File property:
  `map_file(f, writable=)`, `unmap(f)`, mapped `read_at`/`write_at`; (b) a
  `FileMap` handle type with its own `map_read`/`map_write`/`unmap` (a new
  value with no destructor: an unmapped-on-exit table, a generation check
  per use); (c) a struct holding an int id. **(a)**: no new type, the File's
  lifetime is the mapping's, two names.

### 7.7 Revised slice plan (replaces section 6)

| Slice | Content | Closes | Fits 0.1.4 |
|---|---|---|---|
| F1 | `"x"`, `perm=`, compile-time literal mode check; both backends | #1358 | yes |
| F2 | found `fs`; the File-then-int row; `seek`, `tell`; non-sticky regular-file EOF | #1356 | yes |
| F3 | distinct `IoError` codes, `ErrorKind`, `error_kind` | part of #1133 | yes |
| RW | `"r+" "w+" "x+" "a+"`, the reader/writer reconciliation, `read_at`, `write_at` | | yes |
| P1 | the helper pool (core), `VELO_NAT_PARK_OFFLOAD` both backends, the file latch, `open`/refill/drain parking, the park-hoist widening, the native census | | 0.1.5 |
| F4 | `stat`, `stat_file`, `list_dir` (no cap), `make_dir`, `remove_dir`, `rename`, `remove_file`, `copy_file`, all as offload rows | #1386 cap; unblocks #1122 | 0.1.5 |
| F5 | `read_file`, `write_file` (atomic), `append_file` (F5a); `sync`, `close_checked`, the latched write error (F5b) | #1006 | 0.1.5 |
| T1 | `remove_tree`, `walk`, `glob`, `path.fullmatch` | | 0.1.5 |
| L1 | `lock`, `try_lock`, `unlock` | | 0.1.5 |
| M1 | `map_file`, `unmap`, mapped `read_at`/`write_at`, the fault guard | | 0.1.5 |
| F6 | temp, `disk_free`, `readlink`, `chmod`, `fs.resolve`, `path.home`, `path.absolute` | #1386 | 0.1.5 |
| F7 | Windows UTF-16 + long paths for every entry point and the sandbox | | 0.1.5 |
| F8 | `path.dir_*` deprecation; `modules/ls` on `list_dir` | | after F4 |
| later | `follow`, bytes twins and `map_bytes` (#123), the io_uring arm (#1148) | | |

Order: P1 before F4 so no `fs` call is built synchronous and converted later;
F2's `seek`/`tell` and RW's `read_at`/`write_at` are rows that P1 then marks
`OFFLOAD` (`read_at`/`write_at` do I/O; `seek`/`tell` never park). T1 needs
F4's walk primitives; L1 needs only P1's latch (its wait is a timer); M1
needs RW. Each slice keeps section 6's per-slice duties (both backends, a
parity case per call with relative paths, a `--file-root` row per entry
point, a wine run for the Windows arm, NEWS, README, naming.md rows).

- **DEC-FILE-40 — the 0.1.4 cut.** (a) F1, F2, F3, RW in 0.1.4, P1 and the
  rest in 0.1.5; (b) F1-F3 only in 0.1.4; (c) hold 0.1.4 for P1. **(a)**:
  RW is self-contained and the user asked for it now; P1 is a runtime
  project whose census decides how much the latch costs, and 0.1.4 should
  not wait on it.

### 7.8 The base a path resolves against (F4c; agreed with S6a)

`docs/os-api-design.md` 7.1 gives each session a cwd, which on POSIX is a
held directory descriptor and on Windows an absolute path, and asks that
the `*at` seam of F4c take it where the root's descriptor goes today. F4c
builds that seam for the mutations; S6a extends the same parameter to the
opens, `velo_file_meta_rooted` and `velo_file_readdir_rooted`.

```c
typedef struct velo_file_base {
    int dirfd;       /* POSIX: an open directory (O_PATH on Linux) */
    const char *dir; /* its absolute text; Windows joins to it */
} velo_file_base_t;

velo_error_code_t velo_file_make_dir_at(const velo_file_base_t *base,
                                        const char *path, bool parents,
                                        int perm);
velo_error_code_t velo_file_remove_dir_at(const velo_file_base_t *base,
                                          const char *path);
velo_error_code_t velo_file_remove_file_at(const velo_file_base_t *base,
                                           const char *path);
velo_error_code_t velo_file_rename_at(const velo_file_base_t *base,
                                      const char *src, const char *dst,
                                      bool *at_dst);
velo_error_code_t velo_file_copy_file_at(const velo_file_base_t *base,
                                         const char *src, const char *dst,
                                         bool *at_dst);
```

- `base == NULL` is the process default, which is all F4c passes: the
  process cwd (`AT_FDCWD`), or under an active `--file-root` the root.
  This is the default session's cwd record (`AT_FDCWD` plus its text), so
  S6a passes NULL for a task with no session bound.
- With no root, a relative path resolves against `base->dirfd` (POSIX
  `mkdirat`/`unlinkat`/`renameat`/`openat` on it) or is joined to
  `base->dir` (Windows); an absolute path ignores the base. Both ends of a
  rename or a copy resolve against the one base, so an operation captures
  the record once (7.1's rule).
- The base is a CWD ONLY: it confines nothing. With no process root a
  relative path resolves against it freely (`..` and links included), as
  against the process cwd.
- Under a root, a non-NULL base answers `VELO_ERROR_INVALID_ARGUMENT`
  today. DEC-OS-38 has a session under a root keep a ROOT-RELATIVE cwd and
  join it into the path before the call, so it passes NULL with the joined
  path, and the root stays the boundary.
- A session's OWN root (DEC-OS-38, narrower than the process root, or set
  where the process has none) is a separate field S6 adds to the struct
  (its descriptor opened beneath the outer root, and its canonical text for
  the fallback and Windows arms' prefix check), enforced on every arm
  whether or not a process root is active. It is not the base's `dirfd`.
- Windows "absolute" today is `velo_file_root_win_is_absolute`'s: a drive
  letter, `\x` and `/x` all ignore the base. DEC-OS-39 resolves `\x`
  against the base's drive or UNC share and `D:x` against the base when it
  is on D, so S6a narrows the test to drive-qualified and UNC paths in the
  non-NULL-base branch of `velo_file_win_target`.
- The base is borrowed for the call: the caller (an offload job's context,
  for a parked call) holds its reference until the call returns.

`at_dst` tells the caller which path of a two-path call failed, which the
`fs` wrapper turns into the IoError's path.

Windows confinement: `velo_file_win_target` checks the parent lexically,
then opens it and prefix-checks its final path
(`GetFinalPathNameByHandleA`, every reparse point resolved) against the
root's, so a junction or a link in the parent cannot lead a mutation
outside. `velo_file_root_open` asks the same question before any open that
creates or truncates (a writer, a read-write create), opens without
`_O_TRUNC`, checks the opened handle's final path, and only then
truncates, so a refused open has changed nothing outside the root (a
rooted truncate of a hidden or system file therefore succeeds and keeps
its attributes, as `copy_file`'s does, where the unrooted `_O_TRUNC` open
refuses it). A missing parent answers NOT_FOUND only when its nearest
existing ancestor resolves beneath the root, so a mutation's refusal never
tells what exists outside. Between that check and the Win32 call a
concurrent rename can still swap the parent (the fallback arm's resolve-
then-use window, docs/file-root.md): at worst an empty file is created
outside and the handle check refuses it before any write or truncate.
POSIX's kernel arm has no such window.
