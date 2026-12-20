<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# A terminal UI library (gitea #267)

## Current state

Design settled here; slices 1 to 3 shipped, and the user's rulings of
2026-11-03 applied (*The rulings this design follows*). Each item below is
told in full in *Shipped slices in detail*.

- **Slice 1, the terminal layer.** `velo/term.h` (runtime): tty test, colour
  level, size, raw mode, alternate screen, mouse, paste and focus reporting,
  each undone on every way a process ends (*Restore*), and an input pump that
  sends one frame per event on a socket (*Events*). The stdlib `term` module
  holds the simple-case API.
- **Slice 2, buffer and renderer.** The `tui` module: `Rect`, `Cell`,
  `Buffer`, `diff`, `redraw`, `Screen` (real or in memory), `apply`; display
  width over a table from Unicode 16.0.0 (*Unicode width*).
- **Slice 3, layout, widgets, the app loop.** `split`/`layout`, the `Widget`
  protocol and its widgets, `Terminal`/`open_terminal`/`test_terminal`/
  `ticker`, the cheaper renderer, `examples/tui_top.velo`.
- **Later:** the naming pass (R100, 2026-11-03); the shell's line editor
  (#337) and `top` (#225), with `Span`, `Clear` and `hit_test`; typed colours
  and keys (#1133, DEC-1133-4 (a)); optionals and `Column` (#1133,
  DEC-1133-5 (a)).
- **Open:** *Limits*.

Pins: decoder, colour-policy, raw-mode and pump rows (`test_term`), restore
under a pty on both backends (`term_restore`), and the Velo half on both
backends (`test_lang_codegen_term`, `48_tui_widgets.velo`,
`lang_example_tui_top`); the full list is in *Shipped slices in detail*.

## Shipped slices in detail

The record the *Current state* above summarises, slice by slice, with what
pins each.

- **Slice 1, the terminal layer.** `velo/term.h` (runtime, `velo_lib`): tty
  test of a task's stdio slot, colour level (none, 16, 256, truecolor;
  `NO_COLOR`, `FORCE_COLOR`, `TERM=dumb`, `COLORTERM`), size, raw mode, the
  alternate screen, the hidden cursor, mouse, bracketed-paste and focus
  reporting, each undone on every way a process ends (*Restore*), and an input
  pump: a thread that decodes keys, paste, mouse and resizes and sends one
  frame per event on a socket a task parks on (*Events*). The stdlib module
  `term` holds the simple-case API (styled text, a progress line, `size()`,
  `is_tty()`) and `events(ch)`. `examples/term_progress.velo` uses it alone.
- **Slice 2, buffer and renderer.** The `tui` module: `Rect`, `Cell`,
  `Buffer` (wide characters take two cells, combining marks join the cell
  before), `diff` (the bytes from one frame to the next: a cursor move per run
  of changed cells, a style escape per change of style), `redraw`, `Screen`
  over the terminal or in memory (`test_screen`: `take()` is the bytes,
  `lines()` the screen), and `apply`, which reads the renderer's bytes back
  onto a buffer. Display width is `velo_term_width` over a table generated
  from the Unicode Character Database 16.0.0 (*Unicode width*).
- **Slice 3, layout, widgets, the app loop.** `split`/`layout` over the
  `Constraint` sum (*Layout*); the `Widget` protocol and `block`,
  `paragraph`, `list_view`, `table`, `gauge`, `tabs`, `scrollbar`, `input`
  (*Widgets*); `Terminal`, `open_terminal`, `test_terminal` and `ticker`
  (*The app loop*); a renderer that builds a frame's bytes from a list joined
  once and compares a cell as two ints (*Rendering cost*);
  `examples/tui_top.velo`, a `top` over the program's own runtime.
- **The naming pass (2026-11-03).** The modules' names checked against
  `docs/lang/naming.md` (row R100): the closed sets of int consts are enums
  (`term.ColorLevel`, `Mode`, `Modifier`, `KeyModifier`, `MouseKind`,
  `CloseReason`; `tui.Direction`, `Align`, `Border`, `BorderKind`), the
  `Buffer` writers are `put`/`put_str` and the reader `cell`, and the I/O is
  free functions (`tui.draw`, `tui.draw_screen`, `tui.close_terminal`). The
  width table's Unicode notice is `LICENSES/Unicode-3.0.txt` and a `LICENSE`
  row (*Unicode width*).
- **The shell's line editor (#337, 2026-11-05).** `velo --shell` reads its
  lines at a terminal through `term` and a `tui.Input` (docs/shell.md, *Line
  editing and history*). For it, `Input.handle` takes emacs's keys (Ctrl-A/E/
  B/F/D/K/U/W, Alt-B/F), `term.events(ch, line=True)` reads one line (the pump
  takes a byte or a console record at a time and ends after its Enter, so the
  rest stays on the terminal: `velo_term_input_open_line`), `term.is_vt(slot)`
  asks whether the terminal moves its cursor (`velo_term_vt`, which turns a
  console's VT processing on), and `term.color_level(slot)` asks any slot.
- **#267's leftovers and the shell's `top` (2026-11-05).** `Span` and
  `Paragraph.spans` (styled runs, wrapped by `wrap_spans`), the `Clear` widget
  for popups, and `hit_test(areas, x, y)`, the last area holding a cell (None
  for none), for a mouse report against a layout. The shell's `top` (#225) is
  velo over `tui` (`modules/shell/vsh_top.velo`, docs/shell.md *top*): it
  writes `tui.diff`'s bytes itself, since `tui.draw` does not lower in a
  program with pipes (*Limits*).
- **Typed colours and keys (#1133, DEC-1133-4 (a), 2026-12-01).** A colour is
  the sum `term.Color = Default | Indexed | Rgb`, the named sixteen tasks
  (`term.red()`); a key's code is `term.KeyCode = Char | Special | FKey` over
  the enum `SpecialKey`; a stdio slot is `term.Slot`; `Mouse.button` is a
  `MouseButton` (naming.md R177). A `tui.Buffer` cell still packs its style
  into one int: the sum is converted at `_pack_color` / `_color_of` only.
- **Optionals and columns (#1133, DEC-1133-5 (a), 2026-12-01).** `hit_test`
  answers `int | None`, `ListView.selected` and `Table.selected` are
  `int | None` (default None), `Table.header` is a `List[Row]` of none or
  one, and `widths` + `aligns` are one `columns: List[Column]`
  (`tui.column(width, align=Align.LEFT)`; naming.md R178).
- **Open:** *Limits*.

Pins: decoder rows for every key class, the colour policy, the wire text,
raw mode, the screen modes and the pump on a pty and on a console
(`test_term`; wine runs the console row); restore under a pty after a return, a
fault, a stop, a second signal and the deadline, typed keys read by a
program, and a runtime warning held until the screen is left (*Restore*),
both backends (`term_restore`); the Velo half on both backends
(`test_lang_codegen_term`): SGR at every level, the palette mappings, frame
parsing, width classes, wide and combining cells, test-screen byte and screen
goldens, and every diff applied to the last screen giving the next frame;
slice 3's every constraint kind, widget and app-loop helper as cell goldens
(`48_tui_widgets.velo`), the example's first frame (`lang_example_tui_top`,
and natively through `codegen_parity_asan`), and the example driven by keys
on an 80x24 pty on both backends (`term_restore`).

## The rulings this design follows

From the user, on gitea #267 (2026-11-02):

1. Immediate mode, as ratatui: each frame the program draws its whole UI from
   its state into a cell buffer; the library diffs against the previous frame
   and writes only what changed. No retained widget tree, no callbacks.
2. Input, resize, ticks and background results arrive on one `Chan[Event]`:
   receive, update, draw.
3. A widget is a protocol `render(area, buf)`; a mixed list is a sum type. No
   boxing.
4. Mostly Velo, as a stdlib module, over a small C terminal layer in the
   runtime targets.
5. A test backend from the start.
6. The lowest layer also serves the simplest case: a CLI that only wants
   colour or a progress line uses it alone, and the full-screen part sits on
   top of it, not beside it.

And on the questions this design had left open (2026-11-03):

7. Background results: a program's own sum and a forwarder (*The app loop*).
8. `FORCE_COLOR` stays (*Slice 1*'s colour policy).
9. The Unicode data's notice ships as `LICENSES/Unicode-3.0.txt` with a
   `LICENSE` row (*Unicode width*).
10. `term` and `tui` stay the module names; every other name follows
    `docs/lang/naming.md` (R100).

## The layers

| Layer | Where | What it is |
|---|---|---|
| L0 | `include/velo/term.h`, `src/velo/lib/term.c` | the platform: termios or the console, the input pump, restore |
| L1 | `src/velo/lang/stdlib/term.velo` | the simple-case API and the `Event` reader, over L0 |
| L2 | `src/velo/lang/stdlib/tui.velo` | cells, the buffer, the diff, the backends, over L1 |
| L3 | `tui.velo` (slice 3 on) | layout, widgets, the app loop |

L0 is C because it is the platform. Everything that is policy is Velo, and so
runs on both backends: a colour's SGR bytes and its downsampling, what a key
frame means as an `Event`, the cell model, the diff. The two exceptions are
the decoder, which lives in the pump thread because the pump is where the
timing of a lone ESC is known and where Windows hands over key records rather
than bytes, and the width table, which is data.

L0 is reached through `@extern` host-symbol bindings, as `tls` is (libffi
on the VM, a direct call natively). A `-DVELO_EXTERN=OFF` build runs these
modules on the C backend only, like that one.

A full-screen program is L1 with raw mode, the alternate screen and the event
reader turned on, plus L2's buffer written through L1's `write`. Nothing in L2
talks to the terminal except through L1.

## API sketch

The simple case, L1 alone:

```python
import term

task main() -> int:
    """A coloured line and a progress bar."""
    ok = term.style(term.green(), mods=term.Modifier.BOLD)
    print(term.paint("ready", ok))          # plain text when stdout is no tty
    for i in range(101):
        term.status(term.progress_bar(i, 100, 30) + f" {i}%")
    term.status_done()
    return 0
```

- `is_tty(slot) -> bool` for a `Slot` (`STDIN`, `STDOUT`, `STDERR`; stdout by
  default): the running task's slot, so a redirected `print` is not a
  terminal.
- `is_vt(slot) -> bool`: the slot's terminal moves its cursor at the VT escapes
  (`TERM` not `dumb`; a Windows console that takes VT processing).
- `color_level(slot) -> ColorLevel`: `NONE`, `BASIC` (16), `INDEXED` (256),
  `TRUECOLOR`, for stdout by default; the policy is `velo_term_color_policy`'s.
- `size() -> Size` (`cols`, `rows`; 0 when unknown).
- A colour is the sum `Color = Default | Indexed | Rgb`: `Default()` the
  terminal's own, `Indexed(n)` a palette entry, `Rgb(r, g, b)`. The sixteen
  named ones are tasks (`red()`, `bright_blue()`, ...: a const cannot hold a
  struct), `indexed(n)` and `rgb(r, g, b)` clamp, and `rgb_to_256` /
  `rgb_to_16` give the nearest palette entry. A `tui.Buffer` cell packs two
  colours and the attributes into one int, converting at that seam only. An
  attribute set is a `Modifier`, a `@flags` enum (`BOLD`, `DIM`, `ITALIC`,
  `UNDERLINE`, `BLINK`, `REVERSE`, `STRIKE`). `Style` holds `fg`, `bg`, `mods`;
  `style(fg, bg, mods)` defaults each.
- `sgr(style, level) -> str`, `paint(text, style) -> str`,
  `paint_at(text, style, level) -> str`: the bytes for a level, downsampled
  (truecolor to 256 to 16 to nothing: the cube and grey ramp of xterm's
  palette, then the nearest of xterm's sixteen). `paint` asks
  `color_level()`.
- `put(s)` writes exact bytes to stdout and flushes; `status(line)` rewrites
  the current line (`\r`, the line, erase to its end) on a terminal and prints
  nothing elsewhere; `status_done()` ends it.
- Plain line input is the language's own `readline(stdin())`.

Full screen, L1 and L2 (`tui` is slice 2's):

```python
import term
import tui

task main() -> int:
    """Draw, read a key, draw again."""
    if not term.enter(term.Mode.FULL_SCREEN):
        return 1
    defer:
        term.leave()
    ch: Chan[term.Event] = Chan()
    mut screen = tui.terminal_screen()
    mut count: int = 0
    with Domain() as g:
        spawn term.events(ch) inside g
        mut more: bool = True
        while more:
            mut buf = screen.frame()        # a blank Buffer the screen's size
            n = buf.put_str(0, 0, f"keys: {count}", tui.plain())
            tui.draw_screen(screen, buf)    # diff against the last frame, write
            ev: term.Event = recv(ch)       # bound first: see Limits
            match ev:
                case term.Key(term.Char('q'), mods):
                    more = False
                case term.Key(code, mods):
                    count = count + 1
                case term.Resize(cols, rows):
                    screen.resize(cols, rows)
                case term.Closed(reason):
                    more = False
                case _:
                    pass
        term.stop_events()
    return 0
```

A widget (slice 3) is any struct with `def render(self, area: tui.Rect, mut
buf: tui.Buffer) -> None`; a list of mixed widgets is a program's own sum
type, dispatched by `match`, or a `List[tui.Widget]` (*Widgets*).

## Layout

`split(area, direction, constraints, spacing)` returns one `Rect` per
constraint along `Direction.HORIZONTAL` or `VERTICAL`; `Layout` (built by `layout`)
adds `margin_x` and `margin_y`, taken off both sides before the split.
`Constraint` is a sum of six structs, so a list of them is static:

| Constraint | Base size | When space is short | What is left |
|---|---|---|---|
| `Length(n)` | `n` | shrinks | none |
| `Percentage(p)` | `p`% of the space, down | shrinks | none |
| `Ratio(num, den)` | `num/den` of it, down | shrinks | none |
| `Max(n)` | `n` | shrinks | none |
| `Min(n)` | `n` | shrinks after all the others | shared equally when no `Fill` |
| `Fill(w)` | 0 | - | shared by weight |

`sizes(constraints, total, spacing)` is the arithmetic, a pure function:
the space is `total` less the gaps; each segment takes its base; when the bases
overrun the space the segments shrink from the last, the `Min` ones only
after every other is 0; what is left goes to the fills by weight, else to the
`Min` segments, else stays empty at the end. A remainder cell goes to the
first eligible segment, so three `Fill(1)` in 20 cells are 7, 7, 6. This is
not ratatui's constraint solver: one pass, no priorities beyond "Min last",
and a result anyone can work out by hand, which is what a golden needs.

## Widgets

A widget draws inside its `area` and nowhere else (save that writing either
half of a wide character that crosses the area's edge blanks the other half,
as every write does), and only into the cells its content takes; a `Block` is the exception, painting every cell of its area
(it is the panel the others sit on), so a program draws a block first and its
content into `block.inner(area)`. A style is absolute where a widget writes
it, with one exception: a block's border and title styles go `over` its
style, a default colour showing the block's, so a panel's background runs
under its frame. Each widget is a struct with public fields and a building
task of the same name (`block`, `paragraph`, `list_view`, ...) whose
parameters after the first have defaults:

| Widget | Draws |
|---|---|
| `Block` | borders on any `Border` sides (`@flags`) in a `BorderKind` (plain, rounded, double, thick, ASCII), a title placed by `title_align`; `inner(area)` |
| `Paragraph` | lines cut at the edge or wrapped (`wrap`: words whole, a long word cut, by cells), placed by `align`, `scroll` lines skipped; with `spans`, runs of text each in its own `Span` style over the paragraph's (`wrap_spans` wraps them as `wrap` does) |
| `ListView` | one item a row from `list_offset(offset, selected, height, count)`, the selection (`int | None`, None for none) in `highlight_style` across the row after `highlight_symbol` |
| `Table` | a `header` (a `List[Row]` of none or one) and `Row`s in `columns` (`Column(width, align)`: a horizontal layout of the widths, each cell cut and placed by its column's `align`), a row's own style, the selection as in a list |
| `Gauge` | `value` of `total` filled in `filled_style`, the label (the percentage by default) centred, each cell in the style under it |
| `Tabs` | titles with a space either side and a `divider` between, the selected one highlighted |
| `Scrollbar` | a track along the right column or the bottom row, a thumb over the part in view |
| `Clear` | blanks every cell of its area in `style`: drawn first under a popup, it hides what the frame put there |
| `Input` | one line of text scrolled to keep the cursor in view, the cursor's cell in `cursor_style`; `handle(key)` inserts, deletes and moves by characters and words, emacs's keys included |

The text helpers they share are public: `wrap(text, width)`, `truncate(s,
width)`, `pad(s, width, align)`, all in cells, and `Buffer.put_str`, which
already clips to the row. State a widget shows (a selection, an offset, an
input's text) is the program's: a widget is rebuilt from it each frame, which
is what immediate mode means, and `list_offset` is the one piece of view
arithmetic a program keeps between frames when it wants scrolling to stay
put.

`Widget` is a protocol so a `List[tui.Widget]` works, and so does a program's
own sum over widget structs, where a library struct takes part through `from
tui import Gauge` (a `type` declaration does not take a dotted name). A sum
value is not a protocol value, so the sum's `match` rebuilds each variant to
call its `render`; `48_tui_widgets.velo`'s `tui_mixed_widgets` draws the same
screen both ways.

## The app loop

The loop is the program's own, five lines (the ruling's receive, update,
draw), because the helper that would own it needs generics over the
program's state and event types with function-typed parameters. Background
results are the program's own sum plus a forwarder (below). What `tui` gives
is the parts:

- `open_terminal(modes = term.Mode.FULL_SCREEN) -> Terminal ! IoError` enters
  raw mode, the alternate screen and the hidden cursor (or the given
  `term.Mode`) and opens a screen over the terminal; `Terminal.frame()`,
  `area()` and `handle(ev)` (a resize: the next frame redraws at the new size;
  False for every other event). `tui.draw(t, f)` writes a frame and
  `tui.close_terminal(t)` leaves the modes, so `defer: tui.close_terminal(t)`
  follows the open. Writing and leaving are module tasks, not methods, by
  naming.md R11.
- `test_terminal(w, h, level)` is the same over a test screen, entering no
  mode, so a program's draw function runs in a test unchanged.
- `ticker(ch, every_ms)` sends `term.Tick(1)`, `Tick(2)`, ... onto a
  `Chan[term.Event]` (the one `term.events` fills) until its Domain is
  cancelled.

Background results, as the user ruled: the program declares its own sum,
`type AppEvent = TermEvent | Done` with `struct TermEvent: ev: term.Event`,
and a forwarder task of its own, a few lines, moves the terminal's and the
ticker's events onto that channel. The library's `Event` stays the terminal's
own and carries no program value. `examples/tui_top.velo` is the whole
pattern: three jobs send `Progress` results, the reader and a one-second
ticker feed the forwarder, and the loop draws, receives one `AppEvent`, and
updates. A generic forwarder (a channel of any sum holding the terminal's
variants) or a loop helper that owns the loop waits on language features
(*Next*).

## Rendering cost

A frame is a `Buffer` of two lists, the symbols and the styles, a style packed
into one int (`(fg + 1) << 33 | (bg + 1) << 7 | mods`, a colour taking 26
bits), so a changed cell is found with two compares. `frame()` copies the
screen's blank buffer and `draw_screen` copies the frame, each `List.copy()`, one
loop in the runtime. The renderer skips an unchanged row with two list
compares, collects its pieces in a list and joins them once, and `fill` of a
one-cell symbol writes the cells directly. Measured on the desktop box,
microseconds per operation (`bench/tui_render.velo` on a full 240x70 screen
of text; the `tui_top` rows time that example's `draw` and `tui.draw`
over ten frames; "before" is slice 2's renderer; measured before the naming
pass, which changed no loop):

| 240x70 | Debug VM | Release VM | native -O2 |
|---|---|---|---|
| full redraw, before | 218,900 | 7,400 | 440 |
| full redraw, after | 96,700 | 2,950 | 155 |
| diff, every row changed, before | 124,400 | 2,770 | 105 |
| diff, every row changed, after | 59,700 | 950 | 140 |
| three-frame cycle, each frame, before | 536,800 | 24,800 | 1,400 |
| three-frame cycle, each frame, after | 205,400 | 7,000 | 680 |
| `tui_top`'s frame, 80x24, before / after | 43,100 / 21,000 | 1,830 / 770 | 130 / 100 |
| `tui_top`'s frame, 240x70, before / after | 280,500 / 117,900 | 11,200 / 3,600 | 590 / 420 |
| a frame of panels and a 60-row table, after | 223,400 | 7,900 | 910 |

The Debug VM is some thirty times slower than the Release VM on this code;
a Release VM draws a full-screen frame well inside a 16 ms budget, and native
code in under a millisecond.

## Next

Slice 4 per gitea #267, #337 (the shell's line editor and job control) and
#225 (the shell's `top`), and the three leftovers (spans, `Clear`,
`hit_test`) have landed. A loop helper that owns the loop needs
generics over the program's state and event types with function-typed
parameters, and a library forwarder needs a channel typed by any sum holding
the terminal's variants; neither exists, so both wait.

## Output, slots and Windows newlines

Bytes reach the terminal through the running task's stdout slot
(`docs/task-stdio-design.md`): L1's `write` is the language's
`write(stdout(), s)` followed by a flush of the `FILE *` behind a default slot
(`velo_term_flush`), so it orders with `print` and a slot redirected to a file
or a pipe gets the bytes there. Every question L1 asks of "stdout" asks of
the slot: a program whose stdout is a pipe is not on a terminal even when the
process's fd 1 is one.

L0's own writes (a mode's enter and leave sequences) go to the slot's
descriptor once the `FILE *` is flushed, so they order with what the program
wrote. Under `velo_stdio_text_crlf()` a `print`'s `\n` is written `\r\n`,
which a terminal reads as it reads `\n`. L1 and L2 write with `write`, which is
bytes; they need no newline in raw mode, since the renderer positions the
cursor for every run of cells. Raw mode keeps output post-processing on
(`OPOST`), so a program that prints while raw still gets its lines.

## Restore

A mode L0 set must be undone whatever ends the process. `velo_term_restore`
leaves every mode L0 entered: it writes the leave sequences (show the cursor,
mouse and paste reporting off, the main screen back) and puts the saved
termios or console modes back. It uses only `write`, `tcsetattr` and
`SetConsoleMode`, so it may run in a signal handler. L0 hands it to every exit:

| How the process ends | What runs `velo_term_restore` |
|---|---|
| the program leaves (`term.leave`, a `defer`) | the program |
| `main` returns, a fault ends the run, a stop's graceful drain | `atexit` (L0 registers it at the first mode change) |
| the second signal (`_exit` in the handler) | `velo_exit_restore_run` in `stop_signal_exit_now` |
| the deadline's hard exit | the same, on the watcher thread |
| a broken stdout (`_Exit(141)`), an unreachable `match` | `velo_exit_restore_run` before the `_Exit` |

`velo/exit_restore.h` (core) is the hook: a small fixed table of
async-signal-safe functions every `_exit`/`_Exit` in the runtime runs first.
Core cannot call `velo_lib`, so L0 registers itself there. A crash (SIGSEGV,
SIGABRT) runs none of these, and neither does SIGKILL: `reset` is the answer
there, as for every terminal program.

The runtime's own diagnostics (`velo/utils/log.h`: the watchdog's `overran
slice`, a contained fault's warning) would scroll the alternate screen if
written to it: a line ends in a newline, the newline at the bottom row
scrolls, and the renderer's next diff lands on a shifted screen. So while the
alternate screen is up and the diagnostics' stream is that terminal,
`velo_term_mode` holds them (`velo_log_hold_begin`: the last 64 KiB of whole
lines in a static buffer, an older line dropped and counted), and leaving the
screen writes them out after the leave sequence (`velo_log_hold_end`), and so
does `velo_term_restore` (`velo_log_hold_end_bounded`: async-signal-safe like
the rest of the restore, and it gives up after about 50 ms on a lock that a
thread the signal stopped still holds), preceded by `velo: N log line(s)
dropped ...` when any were. A stream that is a file or another terminal is
written at once. Every row of the table above releases the hold; a crash or
SIGKILL loses it with the modes. Pins: `test_log` (the hold, the drop count,
a line longer than the hold, a line for another stream, the bounded end's
give-up), `test_term` (a leave, the restore, a file stream), `term_restore`
(the watchdog's warning on a `tui` screen closed by `close_terminal` and by a
fault, both backends).

In raw mode the terminal sends no SIGINT for Ctrl-C, no SIGTSTP for Ctrl-Z and
no SIGQUIT (`ISIG` off): those are keys. A stop still comes from `kill`,
SIGTERM, SIGHUP (the terminal closing) and the deadline, and each is a row
above.

## Events

### The pump

Input must park, not block a scheduler. A terminal is not a socket, and on
Windows a console handle cannot be waited on by the IO backend (`WSAPoll`
takes sockets alone), so no task reads the terminal. A thread does:
`velo_term_input_open` starts the PUMP, which reads the terminal, decodes, and
sends each event as one frame (`velo_ipc_send_frame`) on one end of a
`velo_ipc_pair`. The other end becomes a `Socket` through the subprocess
module's adopt seam (`velo_subprocess_adopt` and the `subprocess_socket`
builtin, which the shell's stages already use for a descriptor that is no
child's), and `term.events(ch)` is a loop of `sock_recv`, which parks on both
backends and on both platforms, sending each frame's `Event` to `ch`. Nothing in
the compiler or the engine changes, and nothing polls.

The pump ends at `term.stop_events()`, when the program closes its end (on
POSIX the pump sees the peer go), when the terminal reports EOF, or at exit.
One pump runs at a time: a second `events` gets `Closed(CloseReason.NO_TERMINAL)` at once, and a
`stop_events` that comes before its reader has started ends that reader as it
starts. On Windows no wait takes the socket, so the pump looks for the
program's close of its end every 250 ms. It writes
one frame per event, so a slow reader backs up the socket and then the pump,
and the terminal's own buffer holds the rest, which is a terminal's ordinary
backpressure. A program that never stops its reader leaves the pump running
until exit, which costs a blocked thread and nothing else.

On POSIX the pump `poll`s the terminal, its socket (for the peer's close) and a
self-pipe that the SIGWINCH handler and `stop_events` write to; a resize is
read with `TIOCGWINSZ` on the pump. Every signal is blocked on the pump's
thread, so a write to a closed peer is EPIPE there. On Windows it waits on the
console input handle and an event `stop_events` signals, and reads
`ReadConsoleInputW`: a key record with a character is UTF-8 for the decoder,
one without (an arrow on a console with no VT input) maps from its virtual key
after what the decoder holds is sent, and `WINDOW_BUFFER_SIZE_EVENT` is a
resize. With nothing to read, a lone ESC waits 50 ms for the rest of a
sequence before it is the Esc key, on both.

### The wire and the decoder

A frame is text, one event: `k <code> <mods>`, `r <cols> <rows>`, `p <text>`,
`m <kind> <button> <col> <row> <mods>`, `f <1|0>` (focus). A key's code is its
code point, or one of the `VELO_TERM_KEY_*` values above the Unicode range;
`term.parse_event` reads it as a `term.KeyCode`: `Char(c)`, `Special(key)`
(a `SpecialKey`: `UP`, ..., `ESC`) or `FKey(n)`, a code it does not know being
a bad frame. Modifiers are bits, read as a `term.KeyModifier` (`SHIFT`, `ALT`,
`CTRL`); a mouse button of -1 is `MouseButton.NONE`. A paste larger than a frame arrives as several `p`
frames in order.

The decoder (`velo_term_decode`) is a pure function over bytes, so its rows are
unit tests: printable ASCII and UTF-8, the C0 controls (Enter, Tab, Backspace,
Ctrl+letter), ESC alone (after a 50 ms quiet), ESC + key as Alt, CSI and SS3
cursor and function keys with xterm modifier parameters, the `~` keys,
Shift+Tab, focus, SGR mouse (1006) and bracketed paste (2004). A sequence it
does not know is consumed and dropped, never delivered as keys.

### Ticks and background results

The event model is the user's ruling 2: one `Chan[Event]`. L1's `events(ch)` is
the task that receives frames and sends `Event`s, and a ticker is a task that
sleeps and sends `Tick`. The reader is a spawned task and not a call the loop
makes because a parking call whose result is a sum does not lower natively,
and a `Socket` a stdlib task returns cannot move into a spawn (*Limits*): the
ruling's shape is also the one that lowers today. A background result is
the program's own value, so the program's channel carries the program's own
sum (*The app loop*).

### Ctrl-C, the stop path and sigapi

In raw mode Ctrl-C is the key `k 99 4` (`c` with `CTRL`), not a signal, so
neither the default stop nor sigapi's interrupt channel (gitea #936, the
`signals` module: SIGINT sent to a `Chan[int]` the program listens on) sees it.
That is the convention every full-screen program has: Ctrl-C means what the
program says. A program that wants one handling for both arrives at it by
receiving both: the key from the event reader, the signal (a `kill -INT`, or a
Ctrl-C typed while not raw) from sigapi's channel. Leaving raw mode restores
`ISIG`, so a Ctrl-C after `term.leave()` is a signal again.

The two share a primitive in principle: each is a thread outside the runtime
that hands a task something to wake for. The pump does it through a socket,
which needs no engine change, where the watcher sends on a channel and keeps an
idle engine waiting. If the language later grows a general "a foreign thread
sends on a `Chan`" seam from sigapi's, the pump can move onto it, and nothing
above the frame changes.

The shell's Ctrl-C taker (`velo_stop_signal_set_taker`) ends the foreground job.
A TUI program run by the shell in raw mode sends no signal for Ctrl-C, so the
taker sees none; one that ends any way leaves through `atexit` or the
restore hook. A job the shell runs IN ITS OWN PROCESS ends without an exit, so
the shell must call `velo_term_restore` after such a job (*Limits*).

## The test backend

`tui.test_screen(width, height, level)` is a `Screen` in memory. A `Screen`
writes each frame's bytes either to the terminal (`terminal_screen()`) or to a
string: `take()` returns them, so a diff's output is a byte golden, and
`lines()` is the last frame as text, one string per row, so a screen is a
golden. A third check needs neither: `tui.apply(screen, bytes)` interprets the
escapes the renderer writes (cursor position, SGR, erase display, erase line)
onto a copy of a `Buffer`, so "the diff applied to the last screen is the next
frame", text and styles, is asserted over a sequence of frames that move,
restyle and widen text.

A `Screen` is one struct with a switch for where its bytes go, not a backend
protocol: a protocol-typed field would add nothing a test needs, and a second
sink (a pty for a widget test, say) can make it a protocol then.

### The renderer

A frame is a whole `Buffer`. `diff(prev, next, level)` walks the cells in row
order and writes, for each cell that differs in text or style, a cursor move
unless the cursor is already there (after a wide character it is two cells on),
an SGR from a reset when the style differs from the last written, and the
cell's text; a reset ends the output. A wide character's second cell is never
written. A size change, and the first frame, `redraw`: reset, erase the
display, then every cell that is not blank. At `ColorLevel.NONE` no SGR is written
at all.

Real-terminal tests exist where a terminal can: a pty on POSIX (`term_restore`,
in Python's `pty`), and on Windows `test_console_render`'s hidden console,
which wine can read back.

## Unicode width

A cell holds one grapheme's first code point plus any zero-width ones that
follow it. `velo_term_width(cp)` gives 0, 1 or 2:

- 0: the combining marks (general category Mn, Me), the format characters
  (Cf) other than U+00AD, U+200B, the variation selectors, the Hangul medial
  vowels and final consonants (U+1160..U+11FF, U+D7B0..U+D7FF), and the C0
  and C1 controls;
- 2: East Asian Width W or F, which since Unicode 9 includes every
  `Emoji_Presentation` code point;
- 1: everything else.

The table is ranges generated by `tools/gen_term_width.py` from the Unicode
Character Database through Python's `unicodedata` (Unicode 16.0.0 today) into
`src/velo/lib/term_width_ranges.inc` (`velo_term_unicode_version()` says
which); `term_width_fresh` regenerates it and compares, skipping where Python
carries another Unicode. `velo_term_width` is a binary search over its 500-odd
ranges of width 0 and 2, with ASCII answered before it; a surrogate is 0. The
Velo side decodes UTF-8 itself, by bytes, since `str.chars()` in its fallible
form does not lower natively; a byte that starts no valid sequence reads as 0
and takes no cell, as in C.

A cell never holds a control character: `put_str` drops C0, DEL and C1, so
text from outside cannot put an escape on the terminal or put the renderer's
idea of the cursor out of step with it.

The Unicode data is under the Unicode License v3 (SPDX `Unicode-3.0`), a
permissive licence that asks for its copyright and permission notice to go with
copies of the data or their documentation. The table is runtime, so it goes
into every app that imports `tui`, and into the velo executable. The generated
file carries the notice in full and states `... AND Unicode-3.0` on its SPDX
line (its own row in `tools/check_spdx.areas`); `LICENSES/Unicode-3.0.txt`
holds the notice, and a `LICENSE` row says a distribution of such an app
carries it. The licence text was checked offline against two copies Unicode
ships (ICU 78.2's `LICENSE`, CLDR's via babel), identical but for the
copyright years, which are UCD 16.0's (1991-2024); the generated C keeps to
ASCII and writes the © as `(c)`. A ZWJ emoji sequence counts
as the sum of its parts, wider than most terminals draw it; terminals disagree
there, and so does every width table.

## Windows

- Colour and the cursor need VT processing on the console's output
  (`ENABLE_VIRTUAL_TERMINAL_PROCESSING`, Windows 10 1607 on). L0 turns it on
  the first time a program asks for colour or a mode and restores the console's
  mode at exit. A console that refuses it (an old conhost, or wine's, which takes the mode
  and writes the escapes as text) is `NO_COLOR`, and
  the full-screen modes fail with `term.enter` returning false: no emulation
  through `SetConsoleTextAttribute`.
- Raw input clears `ENABLE_LINE_INPUT`, `ENABLE_ECHO_INPUT` and
  `ENABLE_PROCESSED_INPUT` (so Ctrl-C is a key) and sets `ENABLE_WINDOW_INPUT`
  and, where the console takes it, `ENABLE_VIRTUAL_TERMINAL_INPUT`.
- Output keeps the binary-stdout rule: `write` is bytes, a `print` line ends
  in `\r\n`.
- A Windows Terminal or conhost running a MinGW or MSVC build is the target;
  mintty without a ConPTY is not a console and reads as no terminal.

## Limits

- A Debug VM draws a 240x70 frame of `tui_top` in about 120 ms
  (*Rendering cost*): usable, but its scheduler watchdog warns of the slice
  overrun on stderr, which is the terminal. A Release VM and native code are
  well inside a frame.
- Gaps found writing slice 3 (to file): `match recv(ch):` as a statement in a
  Domain body's loop declines natively ("this park loop does not lower in a
  Domain body"), where binding the value first and matching the name lowers;
  a `type` declaration does not take a dotted variant (`type P = tui.Gauge |
  ...`, a parse error), so a library struct joins a program's sum through
  `from tui import`; a sum value does not convert to a protocol its variants
  all satisfy.
- Two language gaps shaped `events(ch)` (both to file): a sync call that parks
  and returns a sum (`-> Event`) declines natively ("the result type does not
  cross the await"), and a `Socket` bound from a stdlib task's return is
  refused as a spawn argument ("may share its Socket with another name").
  Either fixed would allow a `next_event(inp)` call beside `events(ch)`.
- Two gaps the naming pass works around (to file): an enum cannot be built
  from an int (`Mode(3)` is "unknown function"), so `term` and `tui` decode
  bits into `Mode`, `KeyModifier`, `Modifier`, `MouseKind` and `ColorLevel`
  by hand, dropping a bit no member names; and a module `const` of an enum
  type, even `const D: E = E.Y`, cannot be read from an importing module
  (`unbound name 'E'`, the checker and the VM both), which is one reason the
  full-screen set is the member `Mode.FULL_SCREEN` and not a const.
- A job the shell runs in its own process must be followed by
  `velo_term_restore` in the shell, which this lane did not touch (gitea
  #934 holds `modules/shell/vsh.velo`).
- A crash, SIGKILL, and an external SIGTSTP while raw leave the terminal as it
  was: `reset`.
- The Windows console rows that need VT processing run on a real console only
  (MSVC or a native MinGW run); wine has no VT console mode.
- `tui.draw` and `tui.draw_screen` (a `mut` struct passed to a task that
  writes) decline natively in a program that uses pipes, as the shell does
  (to file); such a program keeps its last `Buffer` and writes `tui.diff` with
  `term.put`, as the shell's `top` does.
- The idle engine a program parks in while it waits for a key is the ordinary
  IO wait on the socket; no CPU is spent waiting.
