<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The `time` module

`time` (gitea #1984, naming row R215) is the module for time as a program
sees it; Python's clocks are planned to join it (gitea #1276). Today it holds
`time.sleep(duration)`, which
suspends the running task for `duration` milliseconds while other tasks run.
A duration literal (`50ms`, `2s`) is an int of milliseconds; a size literal
(`4KB`) is refused.

```velo
import time

task main() -> None:
    """Prints tick three times, 100 ms apart."""
    for i in range(3):
        print("tick")
        time.sleep(100ms)
```

- **A statement `time.sleep(d)`** (through `import time` or `import time as
  t`, positionally or as `duration=d`) is the timer park itself: the parser
  lowers it before the check, so it behaves the same in every block context
  (a task or method body, a `with Domain()` body, a `coop` loop, a `match`
  or `select` arm) and on both backends.
- **Under `velo --virtual-time`** (and in `velo --test`) the clock jumps to
  the wake instead of waiting, so a test of a one-minute sleep takes no time.
- **A Domain deadline or `d.cancel()`** wakes a sleeping child at that instant,
  as for any park.
- **Out of range:** a duration outside 0..2^32-1 ms faults at the call.
- **Elsewhere** (`spawn time.sleep(d) inside dom`, `nap = time.sleep`, a call
  inside an expression) the call runs the module's `task sleep`, whose body
  is that same park. A task used as a value that returns None does not lower
  natively yet, so a program holding `time.sleep` as a value runs on the VM.
- A local named like the qualifier (`time = ...`) in a module that imports
  `time` is an error at a statement `time.sleep(...)`: rename the local.
- The old statement `sleep <d>` is gone: it is a parse error that names
  `time.sleep(<duration>)`, and a bare `sleep(d)` that names no task of
  yours says the same. `sleep` is an ordinary name now (your own `task
  sleep` is called bare); `from time import sleep` imports the task, and a
  call of it through that name runs the task, not the inline park: only the
  dotted statement `time.sleep(d)` is the park. The difference shows under a
  Domain deadline: the park is cut at the deadline, while a synchronous call
  of the task (as of any parking task) fails the block with "the Domain's
  deadline expired".
- **Macros:** a procedural macro that reflects a body sees a statement
  `time.sleep(d)` as `ast.Sleep(d)`, the park. A template macro whose body
  holds `time.sleep(d)` is lowered in the macro's module, and at an expansion
  site whose local shadows the qualifier it meets the refusal above.
- `velo --uses time.sleep`, `--callers time.sleep` and `--match
  'time.sleep($d)'` find the lowered statements as the calls they are.

