<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# A terminal IDE for velo: the video mode (gitea #1362)

## Current state (2026-12-11): RULED (DEC-IDE-1..15)

**Built:** E1 (the editor keys; `edit` in docs/shell.md), T6 (the
`settings` layering, gitea #1597), S0a (`velo` -> `velo.core`, DEC-IDE-10
(a1)) and S1: `velo.conf` (`Conf` with `ShellConf` / `IdeConf` /
`EditorConf`, `load()`; R234) and the shell's prompt from `[shell] prompt`
of `velo.toml`. `VELO_CONFIG` names the one file to read, or `none` for the
defaults, which every test harness sets (DEC-IDE-11 (a), R241). LEX: the
line lexer is in the runtime (DEC-IDE-12/13 (a)). ED: the shell's editor is
the standard modules `velo.syntax` / `velo.editor` (R237), and
`Editor.render(area, buf)` draws it into a `tui.Rect` (DEC-IDE-2), both
relicensed to the runtime's licence (DEC-IDE-14 (a)), with the editor's
file side `load` / `save` (DEC-IDE-15 (a)). I1:
`apps-velo/ide.velo` lays out the editor rect, the status row and the shell
strip (section 1, `[ide] shell_percent`; the strip is an empty block until
I2), keys go to the editor, Ctrl-Q is its ^X (a modified buffer asks), a
resize re-lays the rects; `velo apps-velo/ide.velo` on the VM, `velo
--emit-exe` natively (no CMake target, main 2026-12-10). Its tests,
`apps-velo/ide_test.velo` on `tui.test_terminal`, are the nightly
`ide_tests`. I2: the strip runs one `velo --shell` (`$VELO_IDE_SHELL`, as
velo cannot name its own binary) over pipes with `FORCE_COLOR=1`; the pane
(`apps-velo/ide_shell.velo`) keeps its lines as spans through
`tui.ansi_spans` (R238), Ctrl-T moves the focus, Enter sends the input line;
a quit stops a shell that outlives a 2 s grace (`subprocess.terminate`,
R239; one ignoring SIGTERM holds the quit up to about 4 s). I3: F2 shows a
second shell beside the first (DEC-IDE-1; `[ide] two_shells` starts so),
started when first shown and kept running while hidden; Ctrl-T cycles the
editor and the shells shown. Not yet: stderr in the error colour, Ctrl-C to
the shell's job, backspace in the output (dropped), input history,
`COLUMNS` after a resize or F2, a multi-line paste (sent as one line), a cap
on a line that never ends, and the pane's memory, which grows with a long
session's output (about 3 KB a line until per-container compaction, gitea
#2096). I4: F5 / F6 save the buffer and type `velo <file>` or a native
build and run into the shell last in focus (section 4). Ctrl-L redraws
every cell; run it native (section 5, *Running*).

The user, 2026-12-10: an editor pane on top and a shell pane at the bottom,
taking about a fifth of the height; a second mode with TWO shells in that
strip; each shell runs velo programs on the VM and natively, in colour, with
a prompt the user sets. No file selector and no menus yet: they are later
slices of #1362, with the output tabs and the query panel.

**The proposal in one paragraph.** `apps-velo/ide.velo` (DEC-IDE-6) is one
velo program over `term`/`tui`: a `tui.Terminal`, a layout of an editor rect
over a shell strip (DEC-IDE-1), the shell's full-screen editor
(`modules/shell/vsh_editor*.velo`) drawing into the editor rect instead of
the whole screen (DEC-IDE-2), and one or two SHELL PANES. A shell pane is a
child `velo --shell` over pipes (no pty exists in velo yet), started with
`FORCE_COLOR=1`; the pane reads its stdout and stderr as they come, turns the
bytes into styled cells with a small SGR parser (colour and bold survive; any
cursor movement is dropped), and owns the input line itself (a `tui.Input`)
and the shell's prompt comes from the shared settings file `velo.toml`
(`[shell] prompt`), which the shell itself reads through `settings.load`
(DEC-IDE-3, DEC-IDE-4 (c); T6, gitea #1597). A key saves the buffer and
types `velo <file>` or a native build-and-run into the focused shell
(DEC-IDE-5).

**Next:** the video mode is built; the file selector, menus, output tabs
and the query panel are later #1362 slices (section 7, read first).
**Ruled:** DEC-IDE-1..15 (section 6).

## 1. Layout

The screen is the editor rect over the shell strip. The strip is
`max(5, height * shell_percent / 100)` rows (`shell_percent` = 20 by
default, the user's "1/5"), cut back so the editor keeps at least 4 rows
(the editor's floor wins over the strip's), and one status row between
them names the file,
the dirty mark, the focus and the keys. Mode 1 has one shell across the
strip; mode 2 splits the strip into two shells SIDE BY SIDE (DEC-IDE-1),
the right half the wider by an odd column. F2 switches the mode; the
second shell starts the first time mode 2 shows it and runs on while mode
1 hides it, so its lines are there when it comes back. A
resize event re-lays the rects and redraws; each pane keeps its own
scrollback (a bounded ring of lines, 2000 by default).

## 2. The editor pane

The standard modules `velo.editor` (an `Editor` value, its keys and its
frame) and `velo.syntax` (the colouring modes) are the shell's `edit`
(`modules/shell/vsh_editor.velo` keeps the terminal and the file), so `edit`
and the IDE are one editor (#1362: "reuse and grow the shell's editor rather
than a second one"; DEC-IDE-2, R237). `draw(ed, f)` fills a whole frame;
`ed.render(area, buf)` draws the same frame inside `area` only, which makes
an `Editor` a `tui.Widget`. The pane calls `resize(ed, area.width,
area.height)` whenever its rect changes.

## 3. A shell pane

- **Process.** `subprocess` starts `velo --shell` with pipes for stdin,
  stdout and stderr, `FORCE_COLOR=1` and the pane's width in `COLUMNS`; a
  task per output pipe reads chunks and sends them on a channel the UI task
  parks on with the terminal's events (one `select`). Stop is Ctrl-C in the
  pane: it signals the child's foreground job (vsh's `kill`), never the IDE.
  As built (I2): a task per shell owns the Process; its two pumps read
  with a timeout and look at a stop channel after every read. On a quit
  it closes the shell's stdin and gives the output 2 s to end; past that
  the pumps leave, and once they have, `subprocess.terminate` stops the
  shell (R239; also after its output ended by itself), so a job that
  ignores EOF, never stops writing, or a grandchild holding a pipe cannot
  hang the quit. A shell that cannot start, or ends, says so in the pane
  and the IDE runs on.
- **Bytes to cells.** A small parser: printable text, `\n`, `\r`, `\t`,
  backspace, and SGR (`ESC [ ... m`: the 16, 256 and truecolor forms, bold,
  dim, italic, underline, reverse, reset) into `tui.Span`s; every other
  escape is consumed and dropped. stderr's text is drawn in the theme's
  error colour unless it carries its own.
- **The prompt and the input line.** The shell reads its prompt from
  `velo.toml` (DEC-IDE-4 (c), section 5) and prints it; the pane shows the
  child's output, prompt included, and owns a `tui.Input` (history per
  pane) whose Enter sends the line and a newline to the child.
- **Why not a pty now (DEC-IDE-3).** velo has no pty: `subprocess` is pipes,
  and a pty is `openpty` on POSIX and ConPTY on Windows, plus a VT emulator
  (cursor addressing, erase, scroll regions, the alternate screen) as a
  `tui` widget. That is the right end state and its own issue; the video
  mode's programs print lines, which pipes carry.

## 4. Running the current buffer

F5 saves the buffer and sends `velo <file>` to the focused shell; F6 sends a
native build and run (`(d=<tmpdir>; velo --emit-exe -o "$d"/<name> <file> &&
"$d"/<name>)`, DEC-IDE-5): a subshell variable names the long temp directory
once, so the line stays under the shell's 255-byte limit; not `cd`, which
moves only the shell's own directory, not where a program is built or runs.
On Windows (a short temp directory) the executable is named in full.
The command is typed into the shell like the user's own, so it shows in the
pane, its history and its output.

As built (I4): "the focused shell" is the shell last in focus (shell 1
until another has had it), so F5 works from the editor. A modified buffer is
saved first and a failed save runs nothing; a buffer with no name runs
nothing and the editor's note says to write it (^O); F5 / F6 do nothing
while the editor asks a question. The line names the file by its absolute
path (the shell may have changed directory) and the velo of the line is
the shell's own (`$VELO_IDE_SHELL`, else `velo`); a word the shell would
split, unquote or read as an assignment goes in `'...'`. A line over the
shell's 255 bytes is not sent and the note says so. The native build goes
to `<dir>/<stem>` (`.exe` on Windows), `<dir>` the IDE's own directory
(`fs.make_temp_dir`, 0o700, made at the first F6 and removed when the IDE
ends). A line being typed in that shell is kept; while a program runs in
the shell, the line goes to that program's input, as a typed one would.

## 5. Settings, keys, home, self-test

- **Settings:** one shared file, `velo.toml`, read as
  `settings.load[T]("velo")`: `/etc/velo/velo.toml`, then
  `settings.user_dir("velo")/velo.toml` (`~/.config/velo/velo.toml`;
  `%APPDATA%\velo\velo.toml`). No environment layer: `VELO_*` variables
  are the CLI's (docs/cli.md) and would read as unknown keys. Tables:
  `[shell] prompt = "velo> "` (a missing file or key keeps today's
  `velo> `), `[ide] shell_percent = 20`, `two_shells = false`, `[editor]
  tab_width`. A bad file is reported once, `file:line:col: key: message`,
  and the defaults are used. `VELO_CONFIG=<path>` reads that file alone
  (it must exist), `VELO_CONFIG=none` reads none (DEC-IDE-11). The shell
  reads the prompt once in `main` and passes it down its REPL's tasks as an
  argument: no C-side state. `--print-config` prints `settings.dump`.
  How the shell and the IDE share one schema is DEC-IDE-8; where it lives,
  DEC-IDE-9 and DEC-IDE-10.
- **Keys:** F2 toggles one/two shells; Ctrl-T moves the focus
  editor -> shell 1 -> shell 2; F5 run on the VM, F6 run natively (DEC-IDE-7
  for the exact set); the editor's own keys (^O write, ^X leave) unchanged;
  ^Q quits with a dirty-buffer guard; ^L redraws the whole screen (the
  next frame clears it and writes every cell, as after a resize), for when
  something else wrote to the terminal. The runtime's own diagnostics are
  held while the screen is up (docs/tui-design.md, *Restore*). The status
  row's widest key hint names it.
- **Running:** build it native, `velo --emit-exe -o velo-ide
  apps-velo/ide.velo`, then `./velo-ide [file]`. On the VM it works, but a
  frame of a 200x60 screen takes about 450 ms there (natively 1 to 5 ms,
  measured 2026-12-11), so typing lags; the VM's speed is gitea #2119.
- **Home:** `apps-velo/ide.velo` (+ `ide_*.velo` parts), built by the
  two-stage build like the other velo-written apps (DEC-IDE-6).
- **Self-test:** `apps-velo/ide_test.velo` drives the app on
  `tui.test_terminal` with scripted keys and a stub shell (a velo program
  that echoes lines with SGR), comparing screen lines; it runs on the VM and
  natively.

## 6. Decisions (all ruled by the user, 2026-12-10)

- **DEC-IDE-1 Two shells.** (a) side by side in the bottom strip
  (recommended: the strip is short, two halves keep every line visible);
  (b) stacked, each half the strip's height.
- **DEC-IDE-2 The editor.** (a) move `vsh_editor*.velo` where an app can
  import them (a stdlib-internal or `modules/` package both the shell and
  the IDE build against) and let the view draw into a Rect (recommended,
  one editor); (b) copy the editor into apps-velo (two editors; refused by
  #1362's own text).
- **DEC-IDE-3 A shell in a pane.** (a) a child `velo --shell` over pipes plus
  an SGR-only parser now; a pty and a VT widget as their own issue later
  (recommended: measured above, enough for the video mode); (b) build the
  pty (POSIX + ConPTY) and the VT emulator first; (c) run vsh in-process as a
  task (it is velo, but it owns the process's console and its two-stage
  build; much coupling).
- **DEC-IDE-4 The prompt.** (a) the IDE draws it from its settings and starts
  the shell with a new `velo --shell --prompt=<text>` (empty = none), which
  the shell can also read from its own settings later (recommended: the
  prompt stays the shell's, one CLI option); (b) the IDE strips the shell's
  `velo> ` from the stream (fragile: a program may print it); (c) the shell
  reads `[shell] prompt` from a shared `velo.toml` through settings now.
  RULED (c).
- **DEC-IDE-5 Native runs.** (a) `velo --emit-exe` into a temp dir, then run
  it, typed into the shell (recommended: visible, same as by hand); (b) the
  IDE builds in the background and only the run goes to the shell.
- **DEC-IDE-6 Home.** (a) `apps-velo/ide.velo`, a velo-written app with
  its own binary `velo-ide`, built by the two-stage build (recommended: an
  app, not a compiler mode); (b) a `velo --ide` mode of the compiler.
- **DEC-IDE-7 Keys.** (a) F2 one/two shells, Ctrl-T next pane, F5 VM run, F6
  native run, ^Q quit (recommended: nothing a terminal or the editor
  already takes); (b) a prefix key (Ctrl-B as tmux) then a letter.
- **DEC-IDE-8 One file, two readers.** (a) one `@derive[toml]` struct for
  the whole of `velo.toml` (`[shell]`, `[ide]`, `[editor]`) in a module the
  shell and the IDE both build against, decoded strict, so a typo is
  reported whoever reads it (recommended); (b) each reader its own struct
  with `strict=False` (a typo in another program's table goes unreported).
  RULED (a).
- **DEC-IDE-9 Where the shared struct lives.** An import resolves
  only against the embedded stdlib and the entry file's directory
  (DEC-PKG-2); the shell (`modules/shell/`) and the IDE (`apps-velo/`)
  share only the stdlib, and DEC-IDE-2's shared editor hits the same wall.
  A module `velo` already exists (`velo.version()`, the priority and trap
  rows), so a stdlib package named `velo` must merge with or avoid it.
  (a) a stdlib package for velo's own tools, e.g. `velo.conf`: `Conf` with
  `[shell] prompt`, `[ide] shell_percent` / `two_shells`, `[editor]
  tab_width`; `load()` reads `/etc/velo/velo.toml` and the user file
  strictly, no environment layer, a bad file reported once and then the
  defaults; the editor later becomes `velo.editor` / `velo.syntax` there; the
  shell links `settings` and `toml` (recommended; the name reconciled with
  the existing `velo` module, or another name: DEC-IDE-10); (b) build
  `--import-root` (DEC-PKG-10) first so `modules/` can be shared (a bigger
  loader change; every app build passes it); (c) a copy of the struct in
  each reader (breaks DEC-IDE-8's single schema). RULED (a).
- **DEC-IDE-10 The package's name (refines DEC-IDE-9 (a)).** The
  `velo` module is a flat stdlib file (`stdlib/velo.velo`: version,
  priority, trap), and a flat `X.velo` beside a package directory `X/` is a
  load error (DEC-PKG-3), so a `velo/` package cannot sit next to it.
  (a2) a new package `velokit`: `velokit.conf` (`Conf` with `ShellConf` /
  `IdeConf` / `EditorConf`, `load()`), later `velokit.editor` /
  `velokit.syntax`; the `velo` module is untouched (recommended); (a1) turn
  `velo` into a package: today's module moves to `velo.core`
  (`velo.version()` becomes `velo.core.version()`, which breaks every
  `import velo` user and needs a deprecation rename row), plus `velo.conf`;
  (other) another name, e.g. a flat `veloconf` module now (the editor would
  need a second top-level name later). RULED (a1): the struct is
  `velo.conf` (`Conf` with `ShellConf` / `IdeConf` / `EditorConf`, and
  `load()`); the move is its own slice before S1.
- **DEC-IDE-11 Tests and the developer's files.** (a) `VELO_CONFIG`: a path
  replaces the system and user files, `none` reads no file; ctest's
  environment and run_tests.py set `none` (recommended); (b) point
  `XDG_CONFIG_HOME` / `APPDATA` at an empty directory in each harness
  (misses `/etc/velo/velo.toml`). RULED (a), R241.
- **DEC-IDE-12 The highlighter's lexer.** `vsh_syntax` colours through the
  compiler's line lexer, a tool symbol an app cannot link. (a) the line lexer
  moves into the runtime (`velo_lang_rt`), relicensed by its author, and the
  compiler's lexer reads the same rules (recommended: one lexer); (b)
  velo-ide a tool binary linking the compiler; (c) a second tokenizer in
  velo. RULED (a).
- **DEC-IDE-13 What moves with it.** (a) `token.c` whole, the two identifier
  reservations (`mangle_reserved.c`) and the `\x` escape rule, all
  relicensed to the runtime's licence; the rest of `mangle.c` and `string.c`
  stays tool code. RULED (a).
- **DEC-IDE-14 The editor's licence.** `vsh_syntax.velo` and
  `vsh_editor_view.velo` are tool code (GPL); as the standard modules
  `velo.syntax` / `velo.editor` an app links them. (a) relicensed by their
  author to the runtime's LGPL-2.1-or-later with the runtime exception as
  they move (recommended); (b) they stay tool code and velo-ide is a tool
  binary. RULED (a).
- **DEC-IDE-15 The editor's file.** The shell's private `_load` / `_store`
  read and write the file `edit` shows; the IDE needs the same. (a) they
  join `velo.editor` as `load(name, lines) -> Loaded` and `save(name,
  text) -> bool`, relicensed by their author with it (recommended); (b)
  the IDE keeps its own copy. RULED (a) (R237's amendment).

## 7. Deferred

The file selector, the menu bar, tabs of buffers, the Output / Problems /
Native declines / Tests tabs, diagnostics jumping, the query panel
(`--outline`, `--callers`), mouse, git status, format on save: later #1362
slices, each over this layout.
