<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# The shell in velo (gitea #10)

## Current state

Written in velo (`modules/shell/vsh.velo`, native through the C the build
emits for it (docs/two-stage-build.md), and runnable on the VM): the REPL, the command table and `help`,
the POSIX sh language and the `.velosh` runner. The line editor is velo too
(`modules/shell/vsh_edit.velo`, over `term` and `tui`). Still C: the bodies of
the C commands (`builtins.c`, `live_view.c`, `debug_shell.c`), the REPL's plain
line reader, and the tables a session keeps (`shell_scope.c`: variables,
functions, parameters, `for` and `case` words, `&`'s jobs; `shell_history.c`:
the history).

The sh subset is complete for #10: functions, `case`, `( )`, `{ }`, `$(...)`,
`${...}`, positional parameters, `read`, `export`/`unset`/`readonly`,
`x=1 cmd`, globs, `&`, `wait` and `kill`, and the built-ins `[`, `test`, `echo`,
`printf`, `true` and `false`. The dialect is strict POSIX (*The dialect*).
`velo --shell` is the velo REPL on every platform, Windows included, and every
line it reads is the line language's. At a terminal it edits the line and keeps
a history, with a coloured prompt and error lines (*Line editing and history*,
#337), and controls its jobs: `jobs`, `fg`, `bg`, and Ctrl-Z on POSIX (*Job
control*).

| Surface | Runs |
|---|---|
| `velo --shell` | the velo REPL (`vsh`'s `main`), in this process, on every platform |
| `velo --shell-cmd '<line>'` | `exec` on this process's streams; the exit code is the line's status. A text with newlines is read as a script is (a compound, a quote and a `$(` span lines), up to 32 KiB; a line over 255 bytes is refused |
| `velo x.velosh` | `vsh`'s `script`; the exit code is the script's status |

These entry points log at warning unless `--log-level` or `VELO_LOG_LEVEL`
says otherwise (`main.c`), so the engine's start and stop notices stay off a
script's stderr.

## Ctrl-C

In `velo --shell`, SIGINT is the running line's and nothing else's. The process
calls `velo_stop_signal_install` and takes SIGINT with the taker
`velo_apps_shell_catch_interrupts` sets, which leaves a flag (`velo/stop_signal.h`).
The REPL runs a line as a child task and, while it waits for it, reads the flag
every 50 ms (a `select`'s `timeout` arm): nothing can wake a task from the
watcher. The first Ctrl-C cancels the line (`d.cancel()`), so its tasks end at their
next park, and the jobs, the session and the prompt go on, with `$?` 130.

A cancelled stage's `subprocess.call` drops its reply socket, so a program goes
through the launcher's tree stop. A module or C row's stage is a thread, which
takes no TERMINATE: once the line's tasks have ended, the REPL calls
`velo_apps_stage_cancel_foreground` every 50 ms while one of the foreground
line's stages is up (a job's stages are not the Ctrl-C's, as a job's programs
are not; `kill` reaches them), for at most the
launcher's grace and half a second. That sets the stage's flag and sends its
thread SIGURG, so a wait in the kernel returns EINTR, and the thread's next read
or write fails as at a gone reader (`velo_stdio_cancel_bind`); the stage ends with
status 130. The wake can land just before the wait, which is why it repeats.

A C row's body runs on its stage's task, on a scheduler thread, and nothing
interrupts it: its line ends at the Ctrl-C once the body returns. Each such body
is bounded: `eval` by its step limit. `dbg` is the C row that runs on a stage's
thread (below): a `dbg continue` or a step holds the line until the debuggee's
next stop, its end or a Ctrl-C, as gdb's does, with the program's output
streaming as it comes; the Ctrl-C ends the debuggee as `dbg quit` would, the
line's `$?` is 130 and the session goes on. A reader that goes (`dbg continue |
head -n 1`) ends the debuggee the same way, and the stage's status is 141.

A terminal's signal also reaches a program directly, sooner than that, so in
a REPL a pipeline with status 130 ends its line, and a line that ends before the
REPL reads the flag still takes the Ctrl-C at its close. A pipeline in which any
stage ends with 130 has status 130 whatever the stages behind it say: they see
the program's end of file before the REPL reads the flag, and `wc -l` says 0. A
program that exits 130 of itself does the same in a REPL (also one reading a
pipe): a stage's status does not say which it was.

A script, `--shell-cmd` and `-c` have no flag to read: their Ctrl-C is the
process's stop. A 130 is an ordinary status there, as in sh (`sh -c 'kill -s INT
$$'; echo $?` prints 130 and the script goes on); after a program ends 130 the
script waits 0.3 s, once, for the stop that a terminal's Ctrl-C brings to cancel
it, so a Ctrl-C does not let the next command run.

At a prompt a Ctrl-C drops what was typed and prompts again, on a line of its
own, as sh does; the session goes on and `$?` is left. One that comes after
the REPL read a whole line but before the line starts cancels that line, as in
bash: it does not run, and `$?` is 130. SIGTERM and SIGHUP stay
a stop of the whole process, with status 143 and 129.

`velo --shell-cmd` and a script have no prompt to return to, so a signal is their
stop, as for a program, with status 128 + n and a subprocess's tree gone.

On Windows the console's Ctrl-C reaches the same taker (`SetConsoleCtrlHandler`
in `stop_signal.c`, installed for the whole session), and the REPL's wait reads
it the same way. A program on the console gets the event itself, as on POSIX it
gets the terminal's SIGINT, and one that Ctrl-C ends exits STATUS_CONTROL_C_EXIT
(0xC000013A), which the launcher reports as 130 so `$?` and the interrupt pairing
read as on POSIX; no other NTSTATUS is mapped to a signal's 128 + n. At the
prompt the console also ends the pending `ReadConsoleW` with nothing read (`ERROR_OPERATION_ABORTED`), which the prompt's
reader takes for a Ctrl-C and reads again: the CRT's `fgets` would have taken it
for an EOF and ended the session.

## A line

Every line is the line language's, at a prompt as in a script or
`--shell-cmd`: a row of the command table is a command like any other, so it
gets globbing, variables and the built-ins, and a program on PATH is reached by
not being a row or a built-in. `echo` is the shell's own, which splits and
unquotes as sh's does; `command echo` reaches the module, which prints its line
verbatim.

The parser takes no grammar from a command, so `eval` gets its words unquoted and
joined at one blank. A Lisp expression holding one of those bytes, or a string, is
one word in `'...'`: `eval '(< 1 2)'`, `eval '(define x "a b")'`.

Words split as in sh: `'...'` hides everything, `"..."` all but `\` before
`\ " $ \``, and an unquoted `\` the next byte. `#` at the start of a word ends the
line. A `$` that opens none of the forms below is itself. `~` does not expand: a
leading unquoted `~` is a syntax error.

Expansions stand outside `'...'` and are read when their pipeline starts:

| Form | Comes to |
|---|---|
| `$?`, `$#`, `$!`, `$0` | the status before the pipeline, the parameters' count, the last job's id, the script |
| `$1`..`$9`, `${10}`, `$@`, `$*` | the positional parameters: a function's words, or `set --`'s |
| `$name`, `${name}` | the variable, empty when unset |
| `${x:-w}` `${x-w}` `${x:=w}` `${x=w}` `${x:+w}` `${x+w}` `${x:?w}` `${x?w}` | sh's defaults, assignments, alternatives and errors; with `:` an empty value counts as unset |
| `${#x}`, `${x%p}` `${x%%p}` `${x#p}` `${x##p}` | the length; the shortest or longest suffix or prefix `p` matches, removed |
| `$(line)` | `line` run in a subshell; its stdout, the trailing newlines gone |
| `$((expr))` | integers, with `+ - * / %`, `( )`, a sign, and one of `== != < <= > >=`; a name needs no `$`, an unset one is 0, and `$1`, `$(...)` read first |

Unquoted, an expansion splits at `IFS` (blank, tab and newline when it is unset;
none when it is empty), and one that comes to nothing leaves no word; `"$x"` stays
one word and `"$@"` is a word per parameter. A redirect's word is never split.
`$$`, `$-` and `` `...` `` are syntax errors rather than literal text. An error in
an expansion, a division by zero or `${x:?}`, ends the line and a script as sh
ends a script. `$(...)` takes at most 64 KiB, and its status is an assignment's.

A field holding an unquoted `*`, `?` or `[...]` is the paths it matches, sorted
bytewise, against the session directory and under `--file-root`, through the
same listing as `ls`. A dotfile takes a pattern that starts with `.`, which `.`
and `..` match too. A pattern that matches nothing stays the word it was.

`name=value` before any other word is a command of its own, whose status is its
last `$(...)`'s or 0, and `a=1 b=$a` reads left to right. Before a command it is
that command's: exported for its run and put back after it, a function's or a
built-in's as much as a program's. In a longer pipeline it is a subshell's.
Scope 0 is the process's, made from the environment, every name of which it
exports, so a variable lasts for a session or a script, and a program sees the
exported set as its whole environment (`velo_launcher_spawn_env`). The process's
own environment is never written: a stage of a module runs on a thread of this
process. A value holds at most 64 KiB, and past that the line ends with status 2.

| Form | Meaning |
|---|---|
| `a \| b` | stdout of `a` into stdin of `b` |
| `> f`, `>> f`, `< f` | stdout to `f`, truncating or appending; stdin from `f` |
| `2> f`, `2>> f`, `n> f` | the same for stream `n` |
| `2>&1`, `1>&2` | stream `n` becomes what stream `m` is at that point |
| `a; b`, `a & b` | `a`, then `b`; or `a` as a job, and at once `b` |
| `a && b`, `a \|\| b` | `b` when `a`'s status is zero, or nonzero |
| `exit [n]`, `quit [n]` | ends the line and the session or script, which exits with `n` or the last status: `velo --shell`, `--shell-cmd` and a script alike. At EOF `velo --shell` exits with the last line's status, as sh does |
| `f() { ...; }`, `return [n]` | a function, which runs in the caller's scope with its words as the parameters |
| `( list )`, `{ list; }` | a subshell, whose variables, functions and options stay its own and whose `cd` is put back at its end; a group, in place |
| `if`, `while`, `until`, `for x in w...`, `case w in p\|q) list;; esac` | as in sh; with no branch or arm taken, status 0 |
| `break [n]`, `continue [n]` | the `n`th loop out, a literal from 1; status 0 |
| `! a` | the pipeline's status inverted: 1 for zero, else 0 |
| `wait [id...]` | the job's status (an id is `n`, `%n` or `%%`), again for a later `wait id`, 127 for none; bare, 0 once all have ended |
| `kill [-s SIG \| -SIG \| -n NUM] job|pid...`, `kill -l [status...]` | see *kill* |
| `set -o pipefail`, `set +o pipefail`, `set -- w...` | see *Status*; the parameters |
| `shift [n]`, `export`, `readonly`, `unset [-f]` | as in sh; `-p` lists |
| `read [-r] name...` | a line of stdin, a byte at a time, split at `IFS`, the last name taking the rest; 1 at EOF |
| `[`, `test`, `echo`, `printf`, `true`, `false`, `:` | built-ins on every platform; `command name` and a path reach the program |

A compound followed by a pipe, a redirect or `&`, or after a pipe, is a stage: its
text runs there, so `while read -r l; do ...; done < f` and `cmd | while read`
work. Redirects apply left to right: `> f 2>&1` sends both to `f`, and `2>&1 > f`
sends stderr to the old stdout. `&&` and `||` have one level and read left to
right, so `false && a || b` runs `b`.

`exit` that is a whole pipeline is the session's. As a stage it is a subshell's,
as in sh: `exit 7 | cat` ends nothing, and `echo x | exit 7` gives the pipeline
status 7. In a function it ends the caller; in `( )` and `$(...)` only them. A
number outside `0..255` is taken as a byte, and a word that is no number is
status 2, which still ends the line.

`echo` is dash's: `-n` first leaves the newline off, escapes are read, and `\c`
ends the output. `printf` reuses its format while arguments are left, and takes
`%s %b %c %d %i %u %o %x %X %%` with flags, width and precision; no float, and a
negative number in `%o %u %x` prints its sign.

A function's body and a compound that becomes a stage are kept as their source
text, and compiled again where they run: a call, a subshell or a stage compiles
its body as a line compiles. Calls and subshells nest at most 200 deep, past
which the line ends with status 2: a recursion with no end stops.

A job is the and-or list before `&`, in a copy of the scope and with stdin at
EOF, an empty pipe, as sh starts one on the null device. It waits in `shell_scope.c`'s queue until the
run's holder starts it, woken by a byte on a socket, so a job started anywhere,
a function or `$(...)` included, outlives what started it. `$!` is its id. A job
writes to the streams of the line or script, not to a redirect around its own
`&`. The holder is the REPL session's, so a job outlives its line until the
session ends; `--shell-cmd`'s is its line's and a script's the script's. A
session, line or script that ends with a job running waits for none: the job is
stopped, its status is 143 for a later `wait`, and a program it ran gets the
launcher's tree stop, so nothing it holds outlives the process. A job still
queued then, which the holder had not yet started, never runs.

### top

`top [-d SECS] [-n FRAMES] [N]` shows the N busiest live tasks (20 by
default, 1 to 1000), most CPU first and the lower id first between equals: a
row of the table whose body is the shell's own (`modules/shell/vsh_top.velo`;
what a frame shows is `vsh_top_view.velo`'s, which runs alone as its golden),
since it parks and a module stage may not. Its data is `ps`'s, through the
`debug` module: each scheduler's own report. When stdin and stdout are a
terminal whose `TERM` moves the cursor (a session, and a script or
`--shell-cmd` run at one), it takes the alternate screen and draws a frame
every SECS seconds (procps's `-d`: `1`, `0.5`; 1 by default, 0.05 at least)
with `tui` until any key, the input's end, or FRAMES frames, the last of which
stays an interval; a resize redraws, and a screen too short for the rows shows
what fits. Elsewhere (a pipe, a file) it prints FRAMES frames as text, one by
default, a blank line between: `top: up N ms, S schedulers, T tasks`, then the
columns SID (the scheduler), TID (the id `kill` and `proc` take), TYPE (the
type byte, `?` when it does not print), STAT (R ready, S parked on its
mailbox, D on I/O, W on a future, T on a timer), PRIO (the band, `cr` to `df`),
CPU(ms), %UP (CPU time as a share of the engine's uptime: a lifetime share of
one core, not a windowed rate) OVR (slice overruns) and MEM(KB) (bytes held on a Domain memory budget). A wrong word is
`top: usage: ...` on stderr, status 2.

### edit

`edit [--] [file]` edits a text file full screen (gitea #997): a row of the table
whose body is the shell's own (`modules/shell/vsh_editor.velo`: the arguments,
the terminal's modes and keys, the file; the buffer, its keys and its frame are
the standard module `velo.editor`'s, whose golden is
`tests/system/scripts/velo_editor_frames.velo`), since it parks on
the keys. It needs a terminal on stdin and stdout (`edit: needs a terminal`,
status 1, in a pipe or a script's file) and takes the alternate screen. A file
that is not there is a new buffer, made on the first write; a directory, a
device, a FIFO or any other non-regular file is refused (status 1), a relative
name is the session directory's, as a redirect's is, more than one
word (or an option other than `--`) is `edit: usage: ...` (2). The screen is
a title bar (file, `Modified`, `Ln` and `Col`), the text, a message row and the
keys. The keys: the arrows, Home/End (and Ctrl-A/Ctrl-E), PgUp/PgDn, Enter
(splits the line), Backspace and Delete (at a line's end they join), Tab (a
tab character, drawn to the next multiple of 8), any other character typed,
a paste; Ctrl-S saves and Ctrl-O writes (each asking for a name when the
buffer has none; raw mode turns the terminal's XON/XOFF off, so Ctrl-S
reaches the editor), Ctrl-X leaves, asking `Save modified buffer?` first (Y
writes then leaves, N leaves, Esc goes back). The cut buffer is nano's:
Ctrl-K cuts the cursor's line, and consecutive Ctrl-K presses gather their
lines into one cut; Alt-6 copies the line into it the same way and moves
down; Ctrl-U pastes the buffer's lines at the cursor (as often as pressed),
each ending in a line break. Cutting or copying the last line leaves the
cursor past the end, as nano's: a Ctrl-U straight after pastes below the
last line, and a further Ctrl-K or Alt-6 finds nothing. A file is written
as its lines, each ended by a newline, in place (it truncates the file
first); a buffer of one blank line is written as an empty file. Up and Down
keep the screen column. A column is a byte index kept on a character
boundary; a long line scrolls sideways, and search, undo and the wide and combining
characters' cursor are later slices of #997.

The text is coloured by the file's MODE (gitea #1100, the standard module
`velo.syntax`): a row of `modes()` holding a name, the file
names it is for (`*.velo`) and a task that turns a line, and the state the
line before carried out, into styled spans and the state it carries on. The
row is picked by the file's name; a file no row names is plain text (row 0).
Adding a mode is a row. The style names are tree-sitter's capture names
(`keyword`, `type`, `string`, `number`, `comment`, `function`, `constant`,
`operator`, `attribute` for `@` decorators and meta, `error`), and `theme`
is the one table from a capture to a `term.Style`; with no colour
(`NO_COLOR`, `TERM` dumb or unset, not a terminal) every style is plain. The
velo mode reads the compiler's own lexer one line at a time
(`velo/lang/lexer_line.h`, through `line_tokens`), so its colours cannot
drift from the language: a byte or token the compiler refuses (an unknown
escape, `true`, a reserved name) shows as `error`, and a name takes its
colour from its neighbours (after `task`, `struct`, `@`, `->`, a `:` outside
brackets, a call's `(`; a Capitalized name is a type, an ALL_CAPS one a
constant). A triple-quoted string open at a line's end is the state carried;
after a change the buffer re-scans from the first changed line until a line
carries out the state it carried before, and no further than the screen.
A manual mode, and a mode for shell scripts, are later slices of #1100.

#### Syntax colours, measured

`theme` stays ANSI-16, so a profile keeps its own palette. It was tuned for
Ptyxis's built-in Dracula palette (dark variant: ground `#282a36`, text
`#f8f8f2`, read from the Ptyxis resource `palettes/dracula.palette`; its
bright slots are
Dracula's ANSI brights, `bright_red #ff6e6e` among them, and its `bright_black`
is the spec's comment `#6272a4`) for screen recordings.
`python3 tools/syntax_contrast.py` prints, for Dracula, the GNOME default and
Dracula Light, each capture's WCAG 2.2 ratio and APCA Lc (0.0.98G-4g
constants, cited in the script) against the ground, CIEDE2000 between
neighbouring captures, and the same after deuteranope and protanope
simulation (Machado 2009); `--strict` exits 1 on a Dracula miss of the TRUECOLOR theme (today the keyword, 59.7). Targets:
WCAG 4.5, APCA |Lc| 75 (60 for comments, 45 for the TRUECOLOR comment, for the pink and purple
captures, see below, and 45 for the error marker), dE 20 between neighbours (10 under simulation).
YouTube's 4:2:0 encoding halves the colour resolution, so thin glyphs keep
their legibility in luminance: hue alone does not separate captures whose Lc
is alike, which is why weight and slant carry the rest.

| capture | before: slot, WCAG, Lc | now: slot, hex, WCAG, Lc |
|---|---|---|
| keyword | magenta, 5.97, 51.6 | bright_magenta bold, `#ff92df`, 7.07, 59.7 |
| type | cyan, 10.29, 81.0 | bright_cyan italic, `#a4ffff`, 12.43, 93.8 |
| string | green, 10.38, 81.9 | bright_yellow, `#ffffa5`, 13.63, 100.6 |
| number | yellow, 12.74, 95.6 | bright_blue, `#d6acff`, 7.60, 63.2 |
| comment | bright_black, 3.03, 25.1 | bright_black, `#6272a4`, 3.03, 25.1; at TRUECOLOR `#929dbd`, 5.28, 45.5 |
| function | blue, 5.90, 50.7 | bright_green, `#69ff94`, 11.08, 86.1 |
| constant | red, 4.53, 40.4 | bright_blue, `#d6acff`, 7.60, 63.2 |
| operator | default, 13.36, 99.0 | default, 13.36, 99.0 |
| attribute | bright_magenta, 7.07, 59.7 | bright_blue italic, `#d6acff`, 7.60, 63.2 |
| error | bright_white on red, 3.14, 62.7 | black on bright_red bold, 5.80, 48.7 |

Where it follows Dracula's spec (keyword pink, function green, string yellow,
type cyan italic, number and constant purple) it uses the bright slot, which
is lighter in both Dracula and the GNOME palette. Deviations: no ANSI pink,
purple or red slot reaches Lc 75 on this ground (the best, `bright_blue`, is
63.2), so keyword, number, constant and attribute are held to the 60 floor (the
keyword is 59.7, a miss by 0.3, and bold; the number gives up Lc 95.6 as
yellow to follow Dracula's purple); the operator stays the text colour where Dracula says pink
(Lc 99 against 59.7, and one pink fewer beside the keyword); the attribute
is purple italic rather than Dracula's green (green and yellow merge for a
deuteranope beside a string); the error marker is dark text on a light red,
because white on `#ff5555` is 3.14 (the old Lc 62.7 hid a failed WCAG
ratio). Known weak pairs, kept: keyword and number or constant are pink and
purple of alike luminance (dE 12.8; bold separates them), a constant and a
number share a slot, and a type and a plain name merge for a protanope
(italic separates them). Under the GNOME default palette every capture is
lighter than before except the number (yellow 10.21, Lc 72.2 became
`#51a1ff` 6.39, Lc 48.8) and the error marker (3.91, was 5.61), which both
now miss their targets there; Dracula Light
passes everything except the comment (ANSI or TRUECOLOR).

The comment cannot pass with any ANSI slot: `bright_black` is `#6272a4`, 3.03
and Lc 25.1, and the only slots at Lc 60 are `bright_blue` (the number's
colour, which loses the point of a comment) and the greens, yellows, cyans
and whites. The owner's ruling (2026-11-21): at `ColorLevel.TRUECOLOR` alone
(`COLORTERM=truecolor` or `24bit`) the comment row is the RGB `#929dbd`
(Dracula: WCAG 5.28, Lc 45.5, a comment kept quieter than code; target 4.5 and
Lc 45 for this row); every other capture, and every capture at `INDEXED` and
`BASIC`, keeps the ANSI-16 row, and the error marker and the operator are
unchanged. The row is tuned for Dracula's background. On another truecolor
background it is a fixed blue-grey: on the GNOME default ground `#1c1c1f` it
measures WCAG 6.30, Lc 47.9 (better than its ANSI 2.58, Lc 17.7); on Dracula
Light's white it measures 2.70, Lc 52.4, which misses WCAG 4.5 (its ANSI slot
there is 3.02, Lc 56.9, also a miss, so the white ground reads a little
worse in contrast ratio and a little lower in Lc). `tools/syntax_contrast.py`
prints each palette with and without the row; `--strict` judges the TRUECOLOR
theme under Dracula, where the keyword's 59.7 (above) is the one miss left.

### Job control

`jobs`, `fg` and `bg` are rows of the table, on every platform, and take a job
as `kill` does (`%n`, `n`, `%%`, `%+`; none is the current job).

| Command | Does |
|---|---|
| `jobs` | each job not yet told of, `[n]+  State  text`: `Running`, `Stopped`, `Done` or `Exit n`; `+` marks the current job, and a job `&` started shows its `&` |
| `fg [job]` | prints the job's text; a stopped line goes on in the foreground, and a job `&` started is waited for here, its status the line's (a Ctrl-C stops it with INT) |
| `bg [job]` | a stopped line goes on behind the prompt: `[n]+ text &` |

At a prompt, a REPL at a terminal first tells of each job that ended since the
last, as `[n]   Done  text` or `Exit n`; a job `wait` or `jobs` gave the end of
is not told again.

On POSIX, Ctrl-Z while a line runs a program stops it. The terminal sends
SIGTSTP to its foreground process group, the shell's, where a line's programs
are; the shell takes it (`velo_apps_shell_catch_suspend`), the launcher ignores
it, and the programs stop. The line becomes a job, `[n]+  Stopped  text`, and
a prompt reads above it: the REPL frame that ran the line holds it, and the
prompt is one level up (`_repl_loop`'s depth). `fg` takes it back, `bg` lets it
go on behind the prompt (its end is told at a prompt and is not `$?`), and
`kill` stops it, status 128 + n; leaving the session stops it too. Both `fg`
and `bg` continue it with SIGCONT to the process group. A program a job `&`
started runs in a process group of its own (`VELO_LAUNCHER_OWN_GROUP`), so the
terminal's Ctrl-C and Ctrl-Z do not reach it.

Where there is no job control (a script, `--shell-cmd`, `-c`, and a `--shell`
session that is not at a terminal) an asynchronous list ignores SIGINT and
SIGQUIT, as POSIX says: its programs start with both ignored
(`VELO_LAUNCHER_IGNORE_INT`; POSIX only), and `kill -s INT` or `-s QUIT` on such
a job does nothing, so `sleep 3 & kill -s INT $!; wait $!` gives 0 as in dash
and bash. At a terminal a job still ends on INT, status 130.

Only the newest stopped line can come back or go on, since the frames nest: `fg
%1` with a newer `%2` stopped is refused. A line with no program in it does not
stop: a module or a built-in is a thread of the shell, and nothing stopped. A
line `bg` sent on stays in the terminal's process group, so a later Ctrl-C or
Ctrl-Z reaches its programs too, and a Ctrl-Z then stops it with the line in the
foreground; the SIGCONT of `fg` or `bg` continues every stopped line's
programs, not only the one named. Windows has no Ctrl-Z stop: `jobs`, `fg` and
`bg` work on jobs `&` started there.

### kill

`kill [-s SIG | -SIG | -n NUM] job|pid...` stops each job named, and `kill -l
[status...]` prints a signal's name for a number or for a `128 + n` status, or
the names, one per line, with none. It is the shell's own on every platform: it
works on the job table, which only the shell holds. A job is `%n`, a bare `n`
(`$!`'s value), or `%%` and `%+` for the last one started. A signal is a number
from 0 to 64 or a name with or without `SIG`, in any case: `HUP INT QUIT ABRT
KILL USR1 USR2 PIPE ALRM TERM`, numbered as on Linux. TERM is the default and
`--` ends the options.

A job is stopped as the end of its script stops it: its task is cancelled, a
module or C stage it ran is asked to end (`velo_apps_stage_cancel_job`), and a
program it ran gets the launcher's tree stop, SIGTERM and then SIGKILL after the
grace, whatever signal was named. Its status, for a later `wait`, is `128 + n`
for the signal named (143 for TERM, 137 for KILL), so `kill -s USR1` stops a
program that SIGUSR1 would not have killed. A job looks for a `kill` every 10 ms, so
a stop takes up to that long. `kill -s 0` only asks whether the job
exists. A job that has ended and not been forgotten is left as it is, status
unchanged, as a process that has ended and not been waited for is.

Status 0, or 1 when a job is not there (a one-line message names it; the others
are still stopped), or 2 for a line that is wrong: no operand, a name that is no
signal, a word that is no job (`abc`), `-s` with nothing after it. On Windows a
job is stopped through the launcher's tree stop, which has no grace, and only
TERM, KILL and 0 are accepted: another signal is status 2 with a message naming
it (`Windows stops a job with TERM or KILL only`). The status of a stopped job is
still 128 + n there.

A stage a stopped job leaves past the grace keeps the job's id, which a later
job that reuses it can stop with its own `kill`.

`wait` gives a job's status as a value: a job stopped by INT ends with 130, which
`wait` hands back without ending a REPL line as a Ctrl-C's 130 does.

### The dialect

Strict POSIX: what `shellcheck -s sh` accepts. `local`, `[[ ]]`, an array
(`a=(1 2)`, `${a[0]}`), `function f`, `source`, `declare`, `typeset`, `select`,
`let` and `==` in `[` or `test` are syntax errors, one line each, with status 2.
`.`, `exec`, `trap` and `times` are not supported, and are syntax errors too;
`return` outside a function is one. What is still not in the subset never runs
some other way.

## A script

`velo x.velosh` runs each line through the line language, on an engine, with the
process's streams, so `head` reads the script's stdin. It is what `sh` runs of the
same text, within this subset:

- a statement fits one line of at most 255 bytes: no `\` or quote across lines,
  no operator at a line's end, and a `$(...)` closes on its line. A longer line
  is refused and the script goes on, or stops, status 2, inside a compound.
- a function's `{` stands on the line of its `name()`, and a `case` arm's
  patterns and `)` on one line.
- a compound may span lines and runs once its last line is read, so an error in a
  body runs none of it. A line in a session or `--shell-cmd` is whole: a compound
  ends on it. A compound takes no redirect or pipe, and `!` no compound.
- a blank line and a comment leave `$?`, and `#!/bin/sh` is a comment.
- a syntax error ends the script with status 2, and a missing command does not.
- the status is `exit`'s, or else the last command's.
- no `~` or here-documents: each is a syntax error. An unquoted `(` or `)` is an
  operator, so `eval` needs its expression in `'...'`, at a prompt too.
- `break` and `continue` are spelt bare: quoted or from a variable, each is a
  syntax error, and so is either in a nested loop's condition. A number with a
  leading 0 in `$((...))` is refused, since sh reads it as octal.
The file goes through `open`, so `--file-root` holds for a script as it does for a
redirect. `variables.velosh`, `compound.velosh` and a fixture per group of the
subset (`builtins`, `functions`, `case`, `subshells`, `params`, `export`,
`globs`, `jobs`) run under `sh` too, in the same test, which must give the same
stdout and status.

A line compiles to a flat list of steps (`_feed`), which `_run_ops` walks: a loop is
jumps, so a `break` is one, and nothing needs recursion or a task per nesting.
Each pipeline, with its expansion, is a child of that walk, and a `for`'s words are
the host's, so the walk keeps nothing of a pass and a long loop stays flat. A stage
holds only strings, and an error in an expansion can end the line. The gate `velosh_shellcheck` runs `shellcheck --shell=sh
--severity=warning` on every `.velosh` git does not ignore; `set -o pipefail` is
a warning there (SC3040), so a shipped fixture does not use it. The gate's
self-test plants a shellcheck, so its verdicts hold on a box with none.

## A stage

A stage is a language task, and its three stream slots are its wiring. The line's
task sets its slots, spawns the stage, which takes a copy, and moves on, so the
slots of one line never touch another's. The stage applies its own redirects,
which makes a failed `open` that stage's failure and nobody else's.

| The first word | Runs as |
|---|---|
| a row with a module | that module's `main` on a thread of its own (`velo/apps/module_stage.h`) |
| a C row | its handler on the stage's task, into a temporary file; a thread of its own then writes the text |
| a C row marked `on_stage` (`dbg`) | its handler on a thread of its own, writing to the stage's stdout as it goes |
| a special built-in, a function, sh's built-ins, a compound's text | here, with no thread |
| anything else | the launcher, with the slots and the exported variables |

No byte passes through the shell in a module or a program, so a pipe's bound and
its EOF are the kernel's on every edge, and a reader that goes stops its writer. A
C row's text is whole before its first byte goes, and is as bounded as a row's
output is: `eval` by its step limit. A command stage parks
its task on one decimal line, the launcher's reply format, so all these wait the
same way. A C row's stage ends with its handler's status (see *Status*), unless
writing its text fails.

A C row runs on its stage's task because a stage's thread is no scheduler and no
QSBR participant, and `proc` reads what needs one, while
`eval` owns a session. The C command table (`builtins.c`'s `k_c_commands`) is the
one place that says otherwise: its `on_stage` flag marks a body that needs no
scheduler and waits on something outside the shell, `dbg`, whose debuggee runs
on a thread of its own. Such a body may block, so it runs on the stage's thread,
and it watches the stage's cancel (`velo_stdio_cancelled`) for its Ctrl-C; one
`dbg` line runs at a time, and a second says `dbg: busy` with status 1. `vsh.velo`'s
row stays an ordinary C row. Any other C row takes the process's one row flag first. A
task that finds it taken parks and tries again: blocking would stop a scheduler
that the running row's report may be waiting for. So rows in one pipeline run one
at a time, in no set order, and a row on no scheduler thread is refused with 126.
`eval` claims the Lisp session a Lisp job also claims, and a job that holds it
makes the row say so rather than wait for it. Only a host or a test starts such
a job (`velo_lisp_job_create`), which a host cancels with
`velo_lisp_job_request_cancel`; a nursery job likewise
(`velo_nursery_job_request_cancel`). The shell's `kill` reaches neither.

`cd` alone changes the session's directory: the os session's cwd
(`os.chdir`'s, `velo/session.h`), never the process's. A subshell (`( )`,
`$(...)`, and each stage of a pipeline of more than one) runs under a session
of its own, copied from its parent's when it starts, so its `cd` is its own:
it never reaches the stages and jobs beside it, and ends with it; a job
shares the session of the line that started it, so its `cd` moves that one. Every program a line starts runs in the directory, a
program named with a separator (`./prog`, `bin/tool`, `.\stem.exe`) is found
under it, and a redirect, `open`, a glob and `test`'s file operators resolve
a relative name against it. Outside `--file-root` it is the physical
directory: `cd link` goes where the link points and `cd ..` to that
directory's real parent, and a directory the user may not search is refused
(`Permission denied`). When the directory is removed it stays the session's,
as in sh: a relative name fails there, and nothing falls back to the
process's directory. Under `--file-root`, `cd ..` at the root stays there.

No command in the table suspends, so none meets a stage's 126 for a module that
parks.

A blank inside a word reaches a program, a command that takes its line whole
(`echo`) and a module that takes `args: List[str]` (`cat`, `head`, `tail`, `wc`, `grep`, `sed`).
A module reads its line with sh's quotes: `'...'`, and `"..."` with `\"` and `\\`.

## Status

The status is the last stage's, and a stage's status is:

| Status | Meaning |
|---|---|
| 0..125 | what the command returned; a C row's is below |
| 1 | a redirect could not open, or a C row's output failed |
| 2 | a syntax error, a malformed `test`, or a special built-in it could not read |
| 126 | it could not start, was refused, or the line faulted |
| 127 | no such command |
| 128 + n | signal n killed a program |
| 141 | its reader went (a module or C row, or the shell's own write), the same number SIGPIPE gives a program |

A C row follows sh: `proc` and `eval` return 1 for an operand that names
nothing (`proc 99999`), a line that failed to read or evaluate, or a session a
job holds, and 2 for missing operands. `dbg run` returns 1 when it starts no
debuggee. `stats` reports a recording that is off as text and returns 0. `kill`
(the shell's own) returns 1 for a job that is not there and 2 for a mistake in
the line.

`--shell-cmd` and a script exit with it. Under `set -o pipefail` a pipeline's
status is that of the rightmost stage that failed, 0 when none did. The option is
the scope's, so it lasts for a session or a script and a subshell's stays its own. Every stage reports on a
channel, and the line's task counts them after the last stage has ended: a list of
handles does not lower in a Domain body, and a channel does not lower after its
Domain's join, so `_run_stages` is a child with the Domain of its own. A stage
cancelled at a gone stderr reports nothing, which counts as no failure. A
pipeline has at most 128 stages, the channel's literal capacity, which only
`--shell-cmd` can reach.

`$?` is the last status of the session, read by a line's first pipeline and passed
along from there, so a stage reads it as of its pipeline's start. A blank or a
comment leaves it. A line that faulted records no status of its own, so the REPL
gives it 126 at the line's end, and the session goes on.

A diagnostic of the pipeline language, "command not found" among them, goes to
the stage's stderr.

## The REPL

A line's streams are the REPL's: a foreground line has the terminal, so a
program, a module (`head -n 1`, `cat`) and `read` read what is typed, as in sh;
only a job gets the null device. The REPL runs one line at a time, in the
foreground: it reads no further line until the line's tasks have ended, so the
terminal's input has one reader at a time and `exit` after a line does not
cancel it. A line that ran `exit` ends the session when it ends, and
`velo --shell` exits with its status. A line runs in an isolated Domain, so a
fault ends the line and not the session.

Without the line editor (*Line editing and history*), the REPL reads stdin a
line at a time through `velo_apps_shell_read_line`, which
refuses a line over 255 bytes (`velo: line too long (limit 255 bytes)`) and
drains it, so no part of it runs. The prompt's wait holds no scheduler: the loop
asks `velo_apps_shell_input_ready`, which never waits, and parks 20 ms between
asks. On POSIX that is a `poll` of stdin with no timeout, and the read puts
stdin back to blocking first, since a line's read of it leaves it non-blocking.
Windows has no poll on a console, so the ask starts the read on a thread of its
own (`ReadConsoleW` on a console, `fgets` otherwise), and a later ask takes the
line it read. On a Windows console `read` takes its line from the same reader,
since a task cannot park on a console. So the prompt asks between lines and a
line's `read` inside its line: a program has the console to itself unless its
own line's `read` waits beside it (`read v | cmd /c pause`), and a read that a
Ctrl-C's cancel of `read` left pending becomes the next prompt's.

On POSIX a line whose stdin is the terminal gets a second open of it
(`velo_apps_shell_private_terminal`, at the start of a REPL line, `--shell-cmd`
and a script): a task's read makes its open file non-blocking, and the
terminal's own is shared with stdout and with the parent shell, where that
would cut a long output short and outlive the process. A program a line runs
gets a blocking open of whatever its stdin is (`velo_ipc_blocking_view`), so its
first read waits for input rather than failing with EAGAIN.

There is no second process and no socket: the line language writes to its own
streams, so nothing is left to relay. The launcher is forked at the REPL's start,
before the engine's threads.

A session is the process. Scope 0, `$?` and the job queue are process-wide, which
holds because a process has one REPL and the REPL runs one line at a time. A
line `bg` sent on is the exception: it goes on in scope 0 beside the prompt's
lines, sharing their variables and `cd`, where sh's job is a subshell (only its
end is kept off `$?`).

### The prompt

The REPL's prompt is `[shell] prompt` of `velo.toml`, the settings file
velo's own tools share (`velo.conf`, docs/ide-design.md section 5), read once
when the REPL starts; `velo> ` when no file sets it. The files are
`/etc/velo/velo.toml`, then `~/.config/velo/velo.toml` (`$XDG_CONFIG_HOME`;
on Windows `%PROGRAMDATA%\velo\velo.toml`, then
`%APPDATA%\velo\velo.toml`), a missing one skipped:

```toml
[shell]
prompt = "λ "
```

`VELO_CONFIG=<path>` reads that file in place of both (it must exist), and
`VELO_CONFIG=none` reads no file, which every test harness sets (DEC-IDE-11).
A file that does not decode (an unknown key, a wrong type, a missing
`VELO_CONFIG` file) is told of once on stderr, `velo: <file>:<line>:<col>:
<key>: <message>`, and the default prompt is used. The prompt is one line of
printable text (no newline, tab or escape: the line editor counts its cells),
shown as written, in the REPL's green at a terminal; `--shell-cmd` and a
script read no file.

### Line editing and history

When stdin and stdout are both a terminal, the REPL reads each line with its
editor (`vsh_edit.velo`), and elsewhere (a pipe, `--shell-cmd`, a script) with
the plain reader above, unchanged. The editor needs a terminal that moves its
cursor (`term.is_vt()`): `TERM=dumb` gets the plain reader, and so does a
Windows prompt while a cancelled `read`'s console read is still pending.

While it reads, the terminal is raw (`term.enter(Mode.RAW)`), and the keys
come from `term.events(ch, line=True)`, which reads a byte at a time and ends
at the Enter, so what was typed after it stays for the line's programs and the
next prompt, as sh's typeahead does. Raw mode is left before the line runs, so
a program gets the terminal as it was, and every exit restores it
(`velo/exit_restore.h`).

| Key | Does |
|---|---|
| a character, Backspace, Delete, Left, Right, Home, End | edit and move, by characters |
| Ctrl-A, Ctrl-E, Ctrl-B, Ctrl-F | start, end, a character back, on |
| Alt-B, Alt-F | a word back, on |
| Ctrl-D | delete at the cursor; on an empty line, the end of input |
| Ctrl-K, Ctrl-U, Ctrl-W | delete to the end, to the start, the word before |
| Up, Down, Ctrl-P, Ctrl-N | the history, older and newer; past the newest, the line being typed |
| Ctrl-R | search the history back: typing narrows, Ctrl-R again finds an older match, Enter runs it, Ctrl-G drops the search, another key edits the match |
| Ctrl-L | clear the screen |
| Ctrl-C | drop the line and prompt again, `$?` left as it was; at the `> ` prompt, the lines the open quote or `$(` took go too |
| Enter | run the line |

The keys are emacs's only; there is no vi mode and no completion (Tab does
nothing). A line takes at most 255 bytes, the plain reader's limit: a key past
it is not taken. A long line wraps over as many rows as it needs and is drawn
in place with relative cursor moves; a terminal that reports no width is taken
as one that never wraps. A Ctrl-C the session's taker catches while the editor
reads (a `kill -INT`, or Windows' console event) is the Ctrl-C key, save in the
first 200 ms of a prompt, when it is still the last line's: that line's program
was sent it too, and the taker's thread can take it a little late.

The history holds at most 1000 lines and is kept in a file, a line appended as
it is kept: `$VELO_HISTFILE` when set (empty: no file), else
`$XDG_STATE_HOME/velo/shell_history`, else `~/.local/state/velo/shell_history`,
and `%LOCALAPPDATA%\velo\shell_history` on Windows; the directory is made. A
session reads the last 1000 lines back, and a file grown past 2000 is cut to
1000 then. An empty line, a line that starts with a blank, a line the same
as the last, and the lines typed at the `> ` prompt are not kept. The file is the shell's own, read and written whatever
`--file-root` says.

The prompt is bold green and the shell's own error lines bold red, when the
session is a REPL at a terminal and the stream shows colour: `NO_COLOR` turns it
off, `FORCE_COLOR` on, `TERM=dumb` off (`term.color_level`). A program's own
output is never touched.

### The session test

`ctest -R shell_session` (POSIX) replays a whole session on a pseudo-terminal
(`tools/shell_session.py`): the sh subset, a module, `read` and a program
reading what is typed, Ctrl-C at the prompt and during `sleep`, `head -n 1` and
`cat /dev/zero`, no `overran slice` after a wait at the prompt, `help` and
`exit 4`; the editing keys, a wrapped line, Up and Ctrl-R, Ctrl-Z with `jobs`,
`fg`, `bg` and `kill %%`, `stty -a` seeing a
cooked terminal, the coloured prompt and error line, the history file and a
second session reading it back, Ctrl-D, and a third session under `NO_COLOR`.
Its history lives beside its scratch cwd (`XDG_STATE_HOME`), never in the real
home. Each row prints `ok <label>` or `FAIL <label>: <why>`.
`ctest -R test_shell_console` is its Windows twin on a real console
(`tests/unit/test_shell_console.c`), a Unity test per row; wine runs the rows
its console can and skips the Ctrl-C rows and `cmd /c pause` with the reason.
It sends Ctrl-C as the event alone; a typed Ctrl-C (half a line at the prompt,
and during `cmd /c pause`) is checked by hand, because the console host does
not take an injected key record as Ctrl-C (the file's header says what to see).

### The command table

The command table is `vsh.velo`'s `_commands`: each row's name, an alias, the
usage and summary `help` prints, and its body. `help` is generated from it, and
`help name` adds a C row's long help from its task's info record
(`velo_apps_shell_command_help`). A row's body is a module's `main`, which
`k_stage_modules` in `builtins.c` names on the C side, a C function in
`builtins.c`'s `k_c_commands`, or `vsh.velo`'s own (`help`, `exit`). An alias resolves in
velo, so the C side knows each row by its primary name only. A new command is a
row in `_commands` and its body; `test_shell_table_matches_the_c_side` fails
when one half names a command the other lacks.

## Devices

`/dev/null`, `/dev/zero`, `/dev/urandom` and `/dev/random` open on every platform
under those spellings, whatever `--file-root` says, since they hold no file: the
exception sits in `velo_file_root_open`, the chokepoint, so a language `open` has
them as a redirect does. A write to any of them is discarded, and `/dev/null` reads
as an EOF. A longer path that reaches one, or a symlink, stays the root's to judge.

POSIX opens the real device. Windows has none, so `/dev/null` is `NUL` and a read of
the others is a pipe end (`velo_ipc_pipe`) a thread fills, with `rand_s` for the
random two, which ends at the reader's close. It reads, waits and parks as a task's
pipe does. A program's own `open` of one gets none of this on Windows.

`cat` with no flag relays chunks, because a device has no line to stop at and the
bytes are not its to change: it adds no final newline. `head -c n` takes bytes.

## Windows

`velo --shell`, `--shell-cmd` and a script take the whole line language,
pipelines included, on sockets (`docs/task-stdio-design.md`, *Windows*). The
REPL is the same task as on POSIX, which the executable mints with
`velo_apps_shell_repl_create`. The built-ins are
the shell's there too, so `[` works with no program behind it, and a program's
environment is a block CreateProcess takes. `read` drops a line's CR, as a line
reader does, and so does the REPL's reader. `dbg` answers that its shell arm is
POSIX-only and names `velo --debug`.

A program writes `\r\n` where its CRT does, and no stage rewrites that. velo's
own streams are binary there, and `print` writes `\r\n` itself
(`docs/task-stdio-design.md`, *Windows*). A line reader takes a line's `\r` with
its `\n`, so `cat` of a CRLF file gives CRLF once, to a pipe, a file or stdout. A
C command's text, `help`'s and the tool's own messages end in CRLF, as `print`
does; `echo`, `printf` and the line language's diagnostics write the bytes they
are given, LF. There is
no `yes`, `sh` or `tr` unless something put them on `PATH`: a word that is no row
and no program is status 127 as anywhere. A reader that goes closes a program's
stdout, and with no SIGPIPE the program ends only if it heeds the failed write, so
its status is its own and not 141.

## Limits

- The line editor counts the prompt from column 0: after output with no final
  newline, or with a wide character pushed to the next row at a row's edge, a
  wrapped line's redraw is off by those cells, as readline's is; a resize
  takes effect at the next redraw.
- A program a job `&` started runs in a process group of its own: one that
  sets the terminal's modes (or writes under `stty tostop`) gets SIGTTOU and
  stops, while `jobs` says `Running`.
- A line `bg` sent on shares scope 0 with the prompt's lines (*The REPL*).
- `sed` takes `-n -E -e -f` (`-e`/`-f` repeat, and `-ne script` works), a script as the first word, and only these commands: `s/re/rep/` (flags `g` and `p`; any delimiter, but one inside `[...]` ends the pattern; `&`, `\1`..`\9` and `\n` in the replacement), `p`, `d` and `q [status]`, joined by `;` or a newline, with a `#` comment, and the addresses `N`, `$`, `/re/` or `\cREc`, `addr,addr` and a trailing `!` (`q` takes one address). Several inputs are one stream (`$` is the last line of the last). The default dialect is POSIX basic as `grep`'s is. Where GNU sed accepts and this refuses, with status 1: an empty pattern with no pattern before it (an empty one is otherwise the last pattern run), line address 0, a back-reference in a pattern (also with `-E`), a group in the replacement that the pattern lacks, and a pattern the engine cannot compile. A directory is status 2 (GNU's is 4), a missing input 2 (it outranks `q`'s status); a final line without a newline gets one. A search starts inside the whole line, so `^` and `\b` keep their meaning after a match; each match of a long line keeps its text until the line is done, so memory is linear in the matches of a line.
- `grep` takes `-E -F -i -v -c -l -n -q -s -x`, `-e` (repeatable) and `-f`, and groups the letters (`-in`). The default dialect is POSIX basic (`\+ \? \| \( \)` are the operators, the bare characters literal, a `*` that opens the pattern, a group or an alternative is literal, and `\<` / `\>` are the engine's `\b`, so looser than the real word edges); `-E` is the regex engine's own, which is Python-flavoured. `-i` lower-cases the line and the pattern (a class such as `\W` keeps its case), so it is ASCII only. A pattern the engine cannot compile (an unmatched `(`, with `-E` a class holding a raw `[` or `(`, `[[:alpha:]]`, a back-reference) is status 2, not "no match". `-w`, `-o`, `-A/-B/-C`, `-r`, `-H`, `-epat` and `-ve pat` (an option with an argument ending a group) are not there; a directory is an error; matching stops at a NUL byte. A pattern with a leading `-` needs `-e`.
- A C row's body is not interrupted: a Ctrl-C ends its line when the body
  returns (see *Ctrl-C*). `dbg`'s is the exception.
- A `dbg continue` into a stretch of work that never yields (a tight loop)
  takes its Ctrl-C only at the debuggee's next yield: the line ends 130 when
  the REPL stops waiting for its stage, and the debuggee ends at that yield.
- A line is read whole, so `head -n 1 /dev/zero`, `tail /dev/zero` and
  `cat -n /dev/zero` grow until memory runs out. Use `cat` with no flag or `head -c`.
- `head -c` over several files puts no newline between them.
- A stage loop that neither reads nor writes does not end at a cancel, and no
  module has one. On Windows a wait on a pipe end sees the cancel within 50 ms,
  and a module's blocking read of a console does not: it ends at the Ctrl-C
  that also ends the console's read, or at the line typed.
- On a Windows console `read` takes a line of at most 255 bytes, the prompt's
  limit; a longer one is refused as at the prompt and reads as an empty line.
- A job is stopped when its session, `--shell-cmd` line or script ends, where
  sh leaves it running, and one still queued then never runs; its output goes
  to the line's streams,
  never to a redirect around its `&`; and its `cd` moves the session of the
  line that started it.
- A function's body and a `case` arm's patterns each fit their line.
- A quote or `$(` may stay open over at most 32 KiB . A script then stops with status 2; the REPL says so, drops it, and discards lines until one closes it, never running them.
- `kill n` for a number at or below the highest job id issued this session is never a pid: `no such job`, status 1, even once the job is forgotten.
- A line ends a construct only when its quotes and `$(` are closed: an open `'`, `"` or `$(` reads the next line (`> ` at a prompt), and a trailing `\` joins the next line with both gone. A `)` inside a `$(...)`'s `case` pattern counts as the substitution's close, so write such a `case` over its own lines outside the substitution. Ctrl-C at `> ` drops what was typed; EOF there is a syntax error.
- `$!` is a job's id, not a pid. `kill n` signals job `n` when one is live and
  the process `n` otherwise (`kill(2)`; on Windows TERM and KILL end it with
  `TerminateProcess`, exit code 128 + n, and INT is refused: a console event
  reaches every process on the console). A signal named for a *job* still stops
  the job's programs by the launcher's tree stop (TERM, then KILL after the
  grace), whatever the signal: the launcher's reply carries no pid, so the shell
  cannot name a job's program (#952, open).
- A session that ends while a `dbg` line runs (one in the background, `dbg
  continue &`) asks that line to end its debuggee and waits for it, at most
  10 s; past that the line is left to the process's shutdown.
- A C row needs a writable temporary directory (`tmpfile`).
- `--extern-schedulers` does not apply to `velo --shell`.
