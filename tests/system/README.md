# Velo System Tests

System-level integration tests for the Velo runtime. These tests verify command-line argument parsing and runtime behavior.

## Running Tests

```bash
python3 tests/system/run_tests.py <path_to_velo_binary>
```

Example:
```bash
python3 tests/system/run_tests.py ./build/src/velo
```

## CLI Arguments Tested

### `--log-level <level>`
Sets the logging verbosity level: `debug`, `info`, `warning`, `error`, `critical`, `fatal`

### `--log-file <target>`
Redirects log output to:
- `<path>` — write logs to a file
- `stdout` — write logs to standard output
- `stderr` — write logs to standard error

## Current Test Coverage

### Log Level Tests (stderr — the default destination)
These two pass no `--log-file`, so they also pin the DEFAULT: logs go to
stderr, keeping diagnostics out of the program's own stdout (backlog #70).
- **debug_level**: Verifies `--log-level debug` produces verbose output
- **warning_level**: Verifies `--log-level warning` produces quiet output

### Log File Tests (file and stream redirection)
- **log_file_debug**: Verifies `--log-file <path>` writes debug output to a file
- **log_file_warning**: Verifies `--log-file <path>` writes warning-level output to a file
- **log_file_stdout**: Verifies `--log-file stdout` writes to stdout
- **log_file_stderr**: Verifies `--log-file stderr` writes to stderr

### Shell Tests (`--shell`)

Black-box tests of the interactive shell. Commands are piped on stdin and the
shell exits on `exit` or stdin EOF. These use **heuristic matching** — each case
asserts that a set of regex patterns (stable tokens like `Velo version X.Y.Z`,
`SID`, `Quantum:`) appear in stdout — rather than comparing against a fixed
expected file, because the shell's wording and column layout are not yet final.

- **shell_version**: `version` prints a semver version string
- **shell_help_lists_commands**: `help` lists the known commands
- **shell_ps_table**: `ps` prints the SID/STAT table with a row per scheduler
- **shell_proc_detail**: `proc <id>` prints the per-scheduler detail block
- **shell_proc_bad_id**: an out-of-range `proc` id reports "no such scheduler"
- **shell_unknown_command**: an unknown command reports "command not found"
- **shell_eof_shutdown**: closing stdin (no `exit`) still shuts down cleanly

### Script Tests (`velo <script.velosh>`)

Black-box tests of **non-interactive script mode**: `velo` runs the lines of a
`.velosh` file through the velo shell (script mode is selected by the extension)
and exits with the script's status. Fixtures live in `scripts/`, and each is a
script `shellcheck --shell=sh` accepts (gate `velosh_shellcheck`). Each case
asserts both required regex tokens (present) and forbidden ones (absent) over
stdout+stderr, plus the expected exit code.

- **script_runs_and_skips_comments**: `scripts/demo.velosh` runs `version`,
  `echo`, `help`, then `exit`; comment lines never appear as "command not found"
  and the line after `exit` never runs
- **script_comments_only_is_noop**: a file of only comments/blank lines is a
  clean no-op (exit 0, nothing dispatched)
- **script_bad_extension_errors**: a non-`.velosh` path reports "not a Velo
  script" and exits non-zero

## Test Organization

- `expected/` — Expected output files for the CLI/log test cases
- `scripts/` — `.velosh` fixtures for the script-mode cases
- `run_tests.py` — Python test runner (the entry point, its command line and
  the group table): line-containment for the CLI/log cases, regex heuristic
  matching for the shell and script cases
- `systest/` — the groups themselves, one module per family: `common.py`
  (shared helpers and the knobs `run_tests.py` sets), `cli.py`, `nesting.py`,
  `lang.py`, `native.py`, `debug.py`, `net.py` (each module's header lists its groups)

## Adding New Tests

1. Create a test case in `systest/cli.py`'s `run_system_tests` by adding a
   tuple to `test_cases`:
   ```python
   ("test_name", ["--arg", "value"], "expected_output_file.txt")
   ```

2. Generate the expected output file:
   ```bash
   ./build/src/velo --arg value 2>&1 > tests/system/expected/expected_output_file.txt
   ```

3. Run the tests to verify they pass.

For a **shell** case, add a tuple to `SHELL_TEST_CASES` instead — no expected
file is needed, just the regex tokens that must appear in stdout:
```python
("test_name", ["--shell", "--quiet"], "command\nexit\n", [r"required regex"])
```

For a **script** case, drop a fixture in `scripts/` and add a tuple to
`SCRIPT_TEST_CASES` — `(name, script_file, args, required, forbidden, expect_rc)`,
matched over stdout+stderr:
```python
("test_name", "demo.velosh", ["--quiet"], [r"required"], [r"forbidden"], 0)
```

## Implementation Notes

- Timestamps are normalized during comparison to allow tests to run at any time
- Exit codes must be 0 for success
- Test timeout is 5 seconds per test case

## Empty output under wine

Under `--host-wine`, `run_capped` runs a child that exits 0 with empty stdout
and stderr once more, and then reports exit 125 with the reason on stderr
(a starved host has returned exit 0 and nothing from a whole gate's rows). A
row whose program legitimately prints nothing is named in `EMPTY_OUTPUT_ROWS`
(`systest/cli.py`) or passes `empty_ok=True` (the Windows shell rows, whose
redirect targets are their witness). Those are the exceptions a full gate run
found; to re-measure, run `tools/win_system_tests.sh` with
`VELO_SYSTEST_EMPTY_CENSUS=<file>` set: each empty exit-0 child is appended to
the file instead of retried. A row a dead wrapper can still pass is one of
those exceptions with no other witness (`script_comments_only_is_noop`,
`warning_level`, `log_file_warning`, `big_cluster_boot`,
`extern_scheduler_boot`, `ls_zero_on_success`, `cd_zero_on_success`).
