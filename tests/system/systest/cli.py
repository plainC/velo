# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""System-test groups that drive the velo CLI as a black box.

Groups: system (log level/file fixtures), cli_positional, shell (the piped
`--shell` REPL rows), script, head_stdin, misc, module_exit,
module_fault, emit_check, emit_lib and decline_report. Moved verbatim out of
tests/system/run_tests.py, which stays the entry point and owns the group
table.
"""

import sys
import os
import json
import subprocess
import re
import shutil
import tarfile
import tempfile
import time
from pathlib import Path

from . import common, msvc
from .common import (EXAMPLES_DIR, EXPECTED_DIR, SCRIPT_DIR, SYSTEM_TEST_DIR,
    TEXT_UTF8, find_missing_lines, missing_patterns, normalize_output,
    _caged, _mem_capped, run_capped, t,
    timeout_note)
from .codegen_parity import _load_codegen_cflags
from .macro_limits import (run_macro_memory_rows, run_macro_purity_rows,
    run_macro_template_rows)


# Interactive --shell scenarios: (name, args, stdin, required_regexes
# [, stderr_regexes [, status]]). Commands are piped on stdin; the shell exits
# on `exit`, with the last status as sh's does (0 unless the row says), or at
# stdin EOF with 0. Matching is heuristic (token presence), never an exact
# transcript compare.
# Leading anchor for the FIRST output line of a piped `--shell` row (gitea
# #478): the client prints `velo> ` with no newline and a pipe echoes nothing,
# so that line is sometimes glued to its prompt. The rest of each pattern stays
# exact, so a wrong answer still fails.
GLUED = r"^(?:velo> )*"

SHELL_TEST_CASES = [
    # ANCHORED: `version` is a module stage, and this is the coverage of its
    # bytes through the REPL. `^...$` is MULTILINE (missing_patterns compiles
    # with re.MULTILINE), so the banner line — which also says "version
    # 0.1.0", in a different sentence — cannot satisfy it and neither can a
    # trailing space. An EXTRA line is still invisible here;
    # test_shell_version_module_bytes is the byte-exact pin, and it is also the
    # one that ties the digits to VELO_VERSION rather than to \d+.
    ("shell_version", ["--shell", "--quiet"], "version\nexit\n",
     [GLUED + r"Velo version \d+\.\d+\.\d+$"]),
    ("shell_help_lists_commands", ["--shell", "--quiet"], "help\nexit\n",
     [r"\bversion\b", r"\bps\b", r"\bdate\b", r"\buptime\b", r"\bping\b",
      r"\bls\b", r"\bcd\b", r"\bpwd\b", r"\bcat\b", r"\bhead\b", r"\btail\b",
      r"\bwc\b", r"\bproc\b", r"\bkill\b", r"\btop\b", r"\bstats\b",
      r"\bexit\b"]),
    ("shell_help_eval_lists_lisp", ["--shell", "--quiet"], "help eval\nexit\n",
     [r"\bcons\b", r"\blambda\b"]),
    ("shell_ps_table", ["--shell", "--quiet", "--cores", "2"], "ps\nexit\n",
     [r"SID", r"STAT", r"^\s*0\s+\d+\s+[RS]"]),
    # `top` / `stats` (gitea #162): SHAPE only -- the numbers are live. `top`
    # always prints its summary line and column header; `stats` with no
    # recording says how to turn one on (the hook is env-gated, off here).
    ("shell_top_shape", ["--shell", "--quiet", "--cores", "2"],
     "top\nexit\n",
     [GLUED + r"top: up \d+ ms, \d+ schedulers?, \d+ tasks?$",
      r"SID\s+TID\s+TYPE\s+STAT\s+PRIO\s+CPU\(ms\)\s+%UP\s+OVR\s+MEM\(KB\)"]),
    ("shell_top_usage", ["--shell", "--quiet"], "top 0 2>&1\nexit 0\n",
     [r"top: usage: top \[-d SECS\] \[-n FRAMES\] \[N\], N 1\.\.\d+"]),
    # gitea #225: off a terminal `top -n 2` prints two frames, a blank line
    # between, the second after the interval.
    ("shell_top_two_frames", ["--shell", "--quiet", "--cores", "2"],
     "top -n 2 -d 0.1\nexit\n",
     [r"(?s)top: up \d+ ms, [^\n]*\n SID[^\n]*\n.*\n\ntop: up \d+ ms, "
      r"[^\n]*\n SID"]),
    ("shell_stats_off", ["--shell", "--quiet"], "stats\nexit\n",
     [r"stats: no recording is on"]),
    # `date`/`uptime` (gitea #57) are TIME-DEPENDENT by construction, so
    # unlike `version`/`echo` there is no byte-exact pin anywhere for either —
    # emit_deterministic checks the deterministic EMITTED C, never a run's
    # stdout. These rows pin the SHAPE only: a fixed-width UTC line for
    # `date` (never a weekday/month name — this port ships none), and
    # POSIX-`uptime`-style "up H:MM:SS" for `uptime`, anchored so a stray
    # extra line or leading/trailing junk fails it the way shell_echo's
    # anchor catches an added blank line.
    ("shell_date", ["--shell", "--quiet"], "date\nexit\n",
     [GLUED + r"\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2} UTC$"]),
    ("shell_uptime", ["--shell", "--quiet"], "uptime\nexit\n",
     [GLUED + r"up (\d+ days?, )?\d+:\d{2}:\d{2}$"]),
    # `ping` (gitea #57, PING slice) is a TCP CONNECT PROBE, not ICMP — the
    # language has no raw socket and no process-spawn surface (see
    # modules/ping/ping.velo's header). Its round-trip milliseconds are as
    # time-dependent as `date`/`uptime`'s digits, so neither row below pins a
    # number: `shell_ping_usage` needs no network at all (no args is a usage
    # line), and `shell_ping_refused` connects to an all-but-certainly-unused
    # localhost port, which a POSIX TCP/IP stack refuses IMMEDIATELY (an RST,
    # not a timeout) whether or not anything is actually listening elsewhere
    # on the host — so the row is deterministic without arranging a listener.
    # A real successful round trip against a live listener was hand-verified
    # instead (see the slice's report), the same way `date`/`uptime` do not
    # pin their digits either.
    #
    # BOTH PATTERNS ACCEPT AN OPTIONAL LEADING `velo> ` (gitea #478), like the
    # cd/pwd rows below. The client prints `velo> ` with no newline and a piped
    # stdin echoes nothing, so a response frame that arrives BEFORE the client
    # reaches stdin EOF is glued to its prompt (`velo> ping: usage: ...`) — the
    # shell's normal piped shape, the same one shell_prompt_returns_after_*
    # pin. The EOF's own "\n" (the client's draining newline) may land
    # first or the frame may; both orders are accepted. Not an
    # interleave: output always follows its prompt, and on a tty the user's
    # Enter supplies the newline. Reproduce deterministically with
    # `(printf 'ping\n'; sleep 1; printf 'exit\n') | velo --shell --quiet`.
    ("shell_ping_usage", ["--shell", "--quiet"], "ping\nexit\n",
     [GLUED + r"ping: usage: ping <host> <port>$"], [], 1),
    ("shell_ping_refused", ["--shell", "--quiet"], "ping 127.0.0.1 1\nexit\n",
     [GLUED + r"ping: 127\.0\.0\.1:1: connection failed \(\d+\)$"], [], 1),
    ("shell_proc_detail", ["--shell", "--quiet", "--cores", "2"],
     "proc 1\nexit\n",
     [r"Sched:\s*1", r"State:\s*[RS]", r"Ready:\s*\d+", r"Quantum:\s*\d+",
      r"Sync:"]),
    ("shell_proc_bad_id", ["--shell", "--quiet"], "proc 99\nexit\n",
     [r"no such scheduler"], [], 1),
    # ANCHORED, not a bare substring. `echo` at a prompt is the shell's own
    # (dash's); the module's bytes are pinned by test_shell_echo_module_bytes.
    # `^...$` is MULTILINE (missing_patterns compiles with re.MULTILINE), so a
    # trailing space or a leading word fails it.
    ("shell_echo", ["--shell", "--quiet"], "echo hello world\nexit\n",
     [GLUED + r"hello world$"]),
    # `ls` (backlog #80 slice 80-3) lists a real directory's entries, so its
    # output is FILESYSTEM-DEPENDENT by construction — unlike `date`/`uptime`
    # this is not about wall-clock time, but the same reasoning applies: pin
    # the SHAPE against a small, checked-in fixture directory
    # (tests/system/fixtures/ls_fixture: one file, one subdirectory) rather
    # than a byte-exact transcript. Anchored per-line, so a stray extra entry
    # (a future fixture addition) would still pass — the exhaustive escape
    # and cursor-truncation coverage lives in tests/unit/test_file_readdir.c
    # and tests/unit/test_pathlang_dir.c; this is the shape pin that the
    # shell wiring itself is not lying about, the ps/date/ping precedent.
    ("shell_ls_lists_directory", ["--shell", "--quiet"],
     f"ls {SYSTEM_TEST_DIR / 'fixtures' / 'ls_fixture'}\nexit\n",
     [GLUED + r"alpha\.txt$", r"^zeta/$"]),
    ("shell_ls_no_such_directory", ["--shell", "--quiet"],
     "ls velo_shell_test_no_such_directory_at_all\nexit\n",
     [GLUED + r"ls: velo_shell_test_no_such_directory_at_all: "
      r"No such file or directory$"], [], 1),
    # `cd`/`pwd` (backlog #80 slice 80-4, the final file-root slice) — a
    # SESSION-LOCAL cwd, never chdir(2) (DEC-80-6(a)). Reuses `ls_fixture`
    # (already checked in for shell_ls_* above: one file `alpha.txt`, one
    # subdirectory `zeta/placeholder.txt`) as the --file-root, and a sibling
    # directory `cwd_outside_marker/` (one level ABOVE that root, a REAL
    # directory on disk) to prove an escape attempt cannot reach it — the
    # dir_root_escape.velo/file_root_escape.velo precedent applied to `cd`
    # rather than to open()/dir_request(). Every row is rooted; the unrooted
    # arm (an absolute cd accepted, pwd showing the real OS path) is pinned
    # exhaustively at the C layer instead (tests/unit/test_pathlang_cwd.c),
    # which a system row cannot do portably (the real cwd varies by host).
    #
    # EVERY PATTERN BELOW ACCEPTS AN OPTIONAL LEADING `velo> `, on top of the
    # ordinary start-of-line anchor `shell_ls_lists_directory` above uses:
    # measured live (`cat -A` over several runs), a command that follows a
    # SILENT one (`cd`'s success case) sometimes has its own `velo> ` prompt
    # glued to its output with NO separating newline — deterministic on this
    # box for two-or-more-commands-already-buffered sequences, not the
    # ~3-5% single-flake shell_echo's own comment describes elsewhere. Either
    # way the content itself is never corrupted (`cd`/`pwd`'s OWN answer is
    # always the exact text up to the following newline), so anchoring the
    # END and optionally-anchoring the prompt-glued START is the accurate
    # pattern, not a loosened one -- `ls_fixture`'s existing rows never chain
    # a silent command in front of an output one, which is why they never
    # needed this.
    ("shell_pwd_shows_root_then_subdir",
     ["--shell", "--quiet", "--file-root",
      str(SYSTEM_TEST_DIR / "fixtures" / "ls_fixture")],
     "pwd\ncd zeta\npwd\nexit\n",
     [GLUED + r"/$", GLUED + r"/zeta$"]),
    ("shell_cd_into_subdir_then_ls_lists_it",
     ["--shell", "--quiet", "--file-root",
      str(SYSTEM_TEST_DIR / "fixtures" / "ls_fixture")],
     "cd zeta\nls\nexit\n",
     [GLUED + r"placeholder\.txt$"]),
    # ".." AT THE ROOT STAYS AT THE ROOT — DEC-80-6's cd/pwd model gives no
    # meaning to a root's own parent, so this is a silent no-op, not a
    # refusal (unlike the three refusal rows below, which each print a
    # `cd: ...` line).
    ("shell_cd_dotdot_at_root_stays_root",
     ["--shell", "--quiet", "--file-root",
      str(SYSTEM_TEST_DIR / "fixtures" / "ls_fixture")],
     "cd ..\ncd ..\npwd\nexit\n",
     [GLUED + r"/$"]),
    ("shell_cd_absolute_refused",
     ["--shell", "--quiet", "--file-root",
      str(SYSTEM_TEST_DIR / "fixtures" / "ls_fixture")],
     "cd /etc\npwd\nexit\n",
     [GLUED + r"cd: /etc: Permission denied$", GLUED + r"/$"]),
    # THE ESCAPE-PREVENTION ROW: cwd_outside_marker/ really exists one level
    # above the root, and `cd` cannot reach it — the request normalizes to
    # an ordinary root-relative name that does not exist under the root, and
    # reads as an ordinary "no such file", indistinguishable from a typo
    # (the security property itself, not a missing diagnostic).
    ("shell_cd_escape_refused",
     ["--shell", "--quiet", "--file-root",
      str(SYSTEM_TEST_DIR / "fixtures" / "ls_fixture")],
     "cd ../cwd_outside_marker\npwd\nexit\n",
     [GLUED + r"cd: \.\./cwd_outside_marker: No such file or "
      r"directory$", GLUED + r"/$"]),
    ("shell_cd_non_directory_refused",
     ["--shell", "--quiet", "--file-root",
      str(SYSTEM_TEST_DIR / "fixtures" / "ls_fixture")],
     "cd alpha.txt\npwd\nexit\n",
     [GLUED + r"cd: alpha\.txt: Not a directory$", GLUED + r"/$"]),
    # THE WHOLE LOOP: pwd/ls at the root, cd into a subdirectory, pwd/ls
    # there (proving `ls`'s bare form now reads the session cwd — the whole
    # point of `cd`), then back out.
    ("shell_cd_pwd_ls_loop",
     ["--shell", "--quiet", "--file-root",
      str(SYSTEM_TEST_DIR / "fixtures" / "ls_fixture")],
     "pwd\nls\ncd zeta\npwd\nls\ncd ..\npwd\nls\nexit\n",
     [GLUED + r"/$", GLUED + r"alpha\.txt$",
      GLUED + r"zeta/$", GLUED + r"/zeta$",
      GLUED + r"placeholder\.txt$"]),
    # gitea #2199: `cd` moves where every program runs (a pipeline's stage,
    # `$(...)`, a job, a subshell, which puts it back) and where a relative
    # name opens, for a module and a redirect alike. Read-only: the fixture.
    ("shell_cd_moves_programs_and_opens", ["--shell", "--quiet"],
     f"cd '{SYSTEM_TEST_DIR / 'fixtures' / 'ls_fixture' / 'zeta'}'\n"
     "/bin/pwd | sed 's/^/pipe:/'\n"
     "echo \"sub:$(/bin/pwd)\"\n"
     "/bin/sh -c 'echo job:$(pwd -P)' &\nwait\n"
     "(cd .. && /bin/pwd | sed 's/^/inner:/')\n"
     "/bin/pwd | sed 's/^/after:/'\n"
     "cat placeholder.txt | sed 's/^/open:/'\n"
     "sed 's/^/redir:/' < placeholder.txt\nexit\n",
     [r"pipe:.*/ls_fixture/zeta$", r"sub:.*/ls_fixture/zeta$",
      r"job:.*/ls_fixture/zeta$", r"inner:.*/ls_fixture$",
      r"after:.*/ls_fixture/zeta$", r"open:placeholder so git",
      r"redir:placeholder so git"]),
    # A program named with a separator is found under the session directory.
    ("shell_cd_finds_a_relative_program", ["--shell", "--quiet"],
     "cd /bin\n./pwd | sed 's/^/rel:/'\nexit\n",
     [r"rel:(/usr)?/bin$"]),
    # `cat`/`head`/`tail`/`wc` (gitea #269, #270) -- each ANCHORED per line,
    # the shell_echo precedent: a single command per row (never chained with
    # another output-producing command). Each row's first line opens with
    # GLUED (gitea #478): the banner's own `velo> ` can glue to it under load.
    # `text_tools.txt` is a small fixed fixture with
    # two consecutive blank lines (for `-s`) and 5 non-blank lines / 5 words /
    # 26 bytes (for `wc`).
    ("shell_cat_prints_file", ["--shell", "--quiet"],
     f"cat {SYSTEM_TEST_DIR / 'fixtures' / 'text_tools.txt'}\nexit\n",
     [GLUED + r"one$", r"^two$", r"^three$", r"^four$", r"^five$"]),
    ("shell_cat_dash_n_numbers_every_line", ["--shell", "--quiet"],
     f"cat -n {SYSTEM_TEST_DIR / 'fixtures' / 'text_tools.txt'}\nexit\n",
     [GLUED + r"1 one$", r"^2 two$", r"^3 $", r"^4 $", r"^5 three$", r"^6 four$",
      r"^7 five$"]),
    # `main(args: List[str])` in module mode (gitea #286): the shell hands a
    # module factory its ONE unsplit line, and the entry's own prologue now
    # tokenizes it on RUNS of whitespace -- multiple spaces between `-n` and
    # the path, plus a trailing space on the line, must collapse to the SAME
    # two tokens the single-space row above gets, not an empty argv element.
    ("shell_cat_multiple_spaces_collapse_to_one_token",
     ["--shell", "--quiet"],
     f"cat -n   {SYSTEM_TEST_DIR / 'fixtures' / 'text_tools.txt'}  \nexit\n",
     [GLUED + r"1 one$", r"^2 two$", r"^3 $", r"^4 $", r"^5 three$", r"^6 four$",
      r"^7 five$"]),
    ("shell_cat_dash_b_numbers_nonblank_only", ["--shell", "--quiet"],
     f"cat -b {SYSTEM_TEST_DIR / 'fixtures' / 'text_tools.txt'}\nexit\n",
     [GLUED + r"1 one$", r"^2 two$", r"^3 three$", r"^4 four$", r"^5 five$"]),
    ("shell_cat_dash_e_marks_line_ends", ["--shell", "--quiet"],
     f"cat -e {SYSTEM_TEST_DIR / 'fixtures' / 'text_tools.txt'}\nexit\n",
     [GLUED + r"one\$$", r"^two\$$", r"^\$$", r"^three\$$", r"^four\$$",
      r"^five\$$"]),
    ("shell_cat_dash_s_squeezes_blank_lines", ["--shell", "--quiet"],
     f"cat -s {SYSTEM_TEST_DIR / 'fixtures' / 'text_tools.txt'}\nexit\n",
     [GLUED + r"one$", r"^two$", r"^$", r"^three$", r"^four$", r"^five$"]),
    ("shell_cat_missing_file", ["--shell", "--quiet"],
     "cat /tmp/velo_shell_test_no_such_file_xyz.txt\nexit\n",
     [GLUED + r"cat: /tmp/velo_shell_test_no_such_file_xyz\.txt: "
      r"unable to open file$"], [], 1),
    # gitea #925: an option `parse` refuses reaches the shell's output; the
    # status alone prints nothing. `cat` has its own arm, the other three share
    # fileutils.process_files_with_arguments.
    ("shell_cat_bad_option", ["--shell", "--quiet"], "cat --bad\nexit\n",
     [GLUED + r"cat: unknown option '--bad'$"], [], 1),
    ("shell_head_bad_option", ["--shell", "--quiet"], "head --bad\nexit\n",
     [GLUED + r"head: unknown option '--bad'$"], [], 1),
    ("shell_tail_bad_option", ["--shell", "--quiet"], "tail --bad\nexit\n",
     [GLUED + r"tail: unknown option '--bad'$"], [], 1),
    ("shell_wc_bad_option", ["--shell", "--quiet"], "wc --bad\nexit\n",
     [GLUED + r"wc: unknown option '--bad'$"], [], 1),
    # gitea #271: the prompt comes back even when a command prints nothing,
    # else the user is left without a prompt though the session is live. A
    # failing `cat` (matched above) prints an error line, so it cannot pin
    # this by itself: the row below runs a SILENT command (`cd` on success)
    # and asserts the prompt reappears before the next command's own output.
    ("shell_prompt_returns_after_silent_command", ["--shell", "--quiet"],
     "cd /tmp\necho after\nexit\n",
     # The whole prompt sequence, not one line of it: the prompt for the
     # initial read, one after the SILENT `cd`, then `after` and its prompt.
     [r"^velo> (?:\n)?velo> (?:\n)?after\nvelo> "]),
    # ...and the SAME property holds when the silent command is a FAILURE,
    # per the issue's own words ("non-zero return value also shows the
    # prompt"): `cd` to a nonexistent path REPORTS (non-empty output, so
    # this alone does not pin the empty-frame case — the row exists
    # to keep the failing-command case pinned by name), and the prompt must
    # still precede the next command's own output.
    ("shell_prompt_returns_after_failing_command", ["--shell", "--quiet"],
     "cd /velo_shell_test_no_such_dir_xyz\necho after\nexit\n",
     [GLUED + r"cd: /velo_shell_test_no_such_dir_xyz: "
      r"No such file or directory$",
      r"^velo> (?:\n)?after$"]),
    ("shell_head_dash_n_limits_lines", ["--shell", "--quiet"],
     f"head -n 3 {SYSTEM_TEST_DIR / 'fixtures' / 'text_tools.txt'}\nexit\n",
     [GLUED + r"one$", r"^two$", r"^$"]),
    ("shell_head_missing_file", ["--shell", "--quiet"],
     "head /tmp/velo_shell_test_no_such_file_xyz.txt\nexit\n",
     [GLUED + r"head: /tmp/velo_shell_test_no_such_file_xyz\.txt: "
      r"unable to open file$"], [], 1),
    ("shell_tail_dash_n_limits_lines", ["--shell", "--quiet"],
     f"tail -n 3 {SYSTEM_TEST_DIR / 'fixtures' / 'text_tools.txt'}\nexit\n",
     [GLUED + r"three$", r"^four$", r"^five$"]),
    ("shell_tail_missing_file", ["--shell", "--quiet"],
     "tail /tmp/velo_shell_test_no_such_file_xyz.txt\nexit\n",
     [GLUED + r"tail: /tmp/velo_shell_test_no_such_file_xyz\.txt: "
      r"unable to open file$"], [], 1),
    ("shell_wc_default_counts_lines_words_bytes", ["--shell", "--quiet"],
     f"wc {SYSTEM_TEST_DIR / 'fixtures' / 'text_tools.txt'}\nexit\n",
     [GLUED + r" 7  5 26 "
      + re.escape(str(SYSTEM_TEST_DIR / "fixtures" / "text_tools.txt"))
      + r"$"]),
    ("shell_wc_dash_l_counts_lines_only", ["--shell", "--quiet"],
     f"wc -l {SYSTEM_TEST_DIR / 'fixtures' / 'text_tools.txt'}\nexit\n",
     [GLUED + r"7 "
      + re.escape(str(SYSTEM_TEST_DIR / "fixtures" / "text_tools.txt"))
      + r"$"]),
    ("shell_wc_missing_file", ["--shell", "--quiet"],
     "wc /tmp/velo_shell_test_no_such_file_xyz.txt\nexit\n",
     [GLUED + r"wc: /tmp/velo_shell_test_no_such_file_xyz\.txt: "
      r"unable to open file$"], [], 1),
    # gitea #288: `wc`'s old per-line loop assumed every line it saw from
    # `lines(file)` ended in a real '\n', so a file whose LAST line has no
    # trailing newline was over-counted by 1 line and 1 byte.
    # `text_tools_no_trailing_newline.txt` is `text_tools.txt` with its
    # final newline dropped (real `wc`: 6 lines, 5 words, 25 bytes, not the
    # naive-but-wrong 7/5/26).
    ("shell_wc_no_trailing_newline_matches_gnu_wc", ["--shell", "--quiet"],
     f"wc {SYSTEM_TEST_DIR / 'fixtures' / 'text_tools_no_trailing_newline.txt'}\nexit\n",
     [GLUED + r" 6  5 25 "
      + re.escape(
          str(SYSTEM_TEST_DIR / "fixtures" /
              "text_tools_no_trailing_newline.txt"))
      + r"$"]),
    # gitea #288: a `str`'s `len()` is BYTES, not code points, so `wc -b`
    # (this tool's byte-count flag; GNU spells it `-c`) must match GNU
    # `wc -c` over UTF-8 input too. `text_tools_utf8.txt` is
    # "café naïve résumé\n✓ done\n" (real `wc`: 2 lines, 5 words, 31 bytes —
    # é/ï/✓ are 2-3 UTF-8 bytes each, not 1 code point each).
    ("shell_wc_utf8_bytes_match_gnu_wc_dash_c", ["--shell", "--quiet"],
     f"wc -b {SYSTEM_TEST_DIR / 'fixtures' / 'text_tools_utf8.txt'}\nexit\n",
     [GLUED + r"31 "
      + re.escape(str(SYSTEM_TEST_DIR / "fixtures" / "text_tools_utf8.txt"))
      + r"$"]),
    ("shell_wc_utf8_default_matches_gnu_wc", ["--shell", "--quiet"],
     f"wc {SYSTEM_TEST_DIR / 'fixtures' / 'text_tools_utf8.txt'}\nexit\n",
     [GLUED + r" 2  5 31 "
      + re.escape(str(SYSTEM_TEST_DIR / "fixtures" / "text_tools_utf8.txt"))
      + r"$"]),
    # A diagnostic is the session's stderr: the 5th element is stderr's.
    ("shell_unknown_command", ["--shell", "--quiet"], "bogus\nexit\n",
     [], [r"^velo: bogus: command not found$"], 127),
    # No `exit`: the closed stdin pipe must drive a clean EOF shutdown.
    ("shell_eof_shutdown", ["--shell", "--quiet"], "version\n",
     [r"Velo version"]),
    # sh exits with the last command's status at EOF, not 0.
    ("shell_eof_status_is_the_last_lines", ["--shell", "--quiet"],
     "false\n", [], [], 1),
    ("shell_eof_status_zero_after_true", ["--shell", "--quiet"],
     "false\ntrue\n", [], [], 0),
    ("shell_eof_status_a_missing_command", ["--shell", "--quiet"],
     "bogus\n", [], [r"^velo: bogus: command not found$"], 127),
    # gitea #954: a quote or `$(` that runs past a line's end reads on, with
    # the continuation prompt `> ` at a prompt.
    ("shell_open_quote_reads_on", ["--shell", "--quiet"],
     'echo "a\nb"\nexit\n',
     [r"^(?:velo> |> )*a$", r"^b$"]),
    ("shell_open_subst_reads_on", ["--shell", "--quiet"],
     'echo $(echo p;\necho q)\nexit\n', [r"^(?:velo> |> )*p q$"]),
    ("shell_unclosed_if_in_subst", ["--shell", "--quiet"],
     'x=$(if true; then echo a)\nexit\n', [], [r"^velo: syntax error: no fi$"],
     2),
    ("shell_unterminated_quote_at_eof", ["--shell", "--quiet"],
     'echo "a\n', [], [r"^velo: syntax error: a quote or \$\( with no end$"],
     2),
]

# Rows whose program legitimately exits 0 printing nothing on stdout AND
# stderr (measured with VELO_SYSTEST_EMPTY_CENSUS under wine). Every other
# row under --host-wine runs twice on an empty result and then fails (see
# common.run_capped), so a dead wine run cannot pass an exit-status-only row.
EMPTY_OUTPUT_ROWS = frozenset({
    "big_cluster_boot", "extern_scheduler_boot", "ls_zero_on_success",
    "cd_zero_on_success", "script_comments_only_is_noop", "warning_level",
    "log_file_debug", "log_file_warning", "ast_roundtrip_rewrites",
})

# The `velo --test` fixtures (the test_runner_* rows).
VELO_TEST_FIXTURES = SYSTEM_TEST_DIR / "fixtures" / "velo_test"
VELO_TEST_REFUSED = SYSTEM_TEST_DIR / "fixtures" / "velo_test_refused"
VELO_TEST_DOTTED = SYSTEM_TEST_DIR / "fixtures" / "velo_test_dotted"

# Platform-NEUTRAL regex rows: run everywhere, unlike the shell table above
# (whose Windows skip is about the POSIX --shell server, not about these).
# Same (name, args, stdin, patterns) shape, same missing_patterns matcher.
MISC_TEST_CASES = [
    # `--version` HAD NO COVERAGE AT ALL, and it prints the same LINE the
    # shell's `version` command does — from a second copy of the format in
    # main.c. Since that command moved to velo (shell-rewrite slice 2) the two
    # copies are in two LANGUAGES, so the shape is worth a row: the constant is
    # single-sourced (VELO_VERSION), the line is not. `^...$` is MULTILINE, so
    # a trailing space or an extra word fails. Anchored to end-of-line only —
    # the digits are `\d+` here rather than the macro, because a system row
    # runs a built binary and has no macro to read; the two byte-exact pins
    # that DO tie the digits to VELO_VERSION are test_shell_version_to_buffer
    # (the C backend, through the command) and test_vm_velo_version (the VM).
    ("cli_version_flag", ["--version"], "",
     [r"^Velo version \d+\.\d+\.\d+$"]),
    # THE CROSS-CORE WIRING PIN: --xcore-selftest boots a REAL 2-core
    # cluster through run_cluster and proves one core-0 -> core-1 message
    # delivery, and its EXIT STATUS reflects delivery too. Only a run of
    # the actual binary can hold this — every unit and integration test
    # wires its own pipeline by construction, which is exactly how
    # velo_pipeline_init went uncalled by production for two years while
    # the whole suite stayed green (cross-core send/signal simply returned
    # false in shipped binaries; found by the scheduler-scale design
    # review, 2026-08-18). An un-wired boot prints the FAILED line and
    # exits 1 (teeth-checked by plant). Windows runs this row: run_cluster,
    # threads and the bus matrix are all platform-neutral.
    ("xcore_selftest", ["--quiet", "--xcore-selftest"], "",
     [r"xcore selftest: ok"]),
    # THE BIG-CLUSTER BOOT PIN (scheduler-scale S3): boots a 512-core
    # cluster through the REAL run_cluster and drains it. Nothing else in
    # the suite boots past a handful of cores, so a future MAX-sized
    # stack array in run_cluster (the class S3 moved to the heap — ~150 KB
    # of frame at the 4096 ceiling) would be invisible until a user ran
    # --cores large. Measured 0.09 s / 9 MB, so it is cheap to keep.
    ("big_cluster_boot", ["--quiet", "--cores", "512"], "", []),
    # THE DEDICATED-SCHEDULER BOOT PIN (scheduler-scale S4, semantics
    # UPGRADED by Q3): boots 2 ordinary + 2 dedicated extern schedulers
    # through the REAL run_cluster. Since Q3 an idle dedicated engine
    # PARKS on the shared sync pair instead of clean-exiting, so this
    # row EXERCISES the no-dispatch idle lifecycle (park, ordinary
    # drain, staged shutdown, wake, join) — but NOT deterministically:
    # with nothing pacing the boot, a dedicated engine can observe the
    # shutdown flag before it ever reaches the deep-sleep arm (the Q3
    # review measured a shutdown-loss plant hanging this row 23/30, a
    # 77% pin). The DETERMINISTIC pin for the park/wake/shutdown path
    # is xcore_selftest_extern_hold below, whose ACK handshake paces
    # the run; this row's job is the bare boot + join with dedicated
    # indices present.
    ("extern_scheduler_boot",
     ["--quiet", "--cores", "2", "--extern-schedulers", "2"], "", []),
    # THE DEDICATED-HOLD PIN (scheduler-scale Q3 — S5 prerequisite 1):
    # --xcore-selftest with --extern-schedulers targets the LAST
    # DEDICATED scheduler and the sender parks 50 ms first — ~150x the
    # window in which a pre-Q3 dedicated engine had already clean-exited
    # — so the `ok` line proves a dedicated engine was HELD parked,
    # woken by the cross-core dispatch broadcast, and ran the receiver.
    # The receiver ACKs BACK and the sender blocks on it, then holds
    # 20 ms more (review-prescribed): the ACK keeps core 0 alive until
    # the receiver has provably run (closing the shutdown-discard race
    # on this row), and the extra hold means the dedicated engine has
    # RE-PARKED when the staged shutdown fires. Teeth, all re-planted
    # after the ACK redesign: hold neutered -> exits 1 with no ok;
    # shutdown request lost -> hangs 20/20 (was 12/20 pre-ACK); wake-all
    # anchor reverted to index 0 -> hangs 20/20 (the ordinary schedulers
    # hold no sync pair, so an index-0 broadcast reaches nobody).
    ("xcore_selftest_extern_hold",
     ["--quiet", "--xcore-selftest", "--extern-schedulers", "1"], "",
     [r"xcore selftest: ok"]),
    # THE LANG-BOOT TIER PIN (scheduler-scale Q3b — S5 prerequisite 2):
    # `velo --extern-schedulers 2 <prog.velo>` boots the dedicated tier
    # beside the VM's single-core engine (velo_extern_tier_boot: bus
    # tables sized to 3, pool primed with ids 1-2, dedicated engines
    # parked on their shared pair) and must still produce the program's
    # exact output and EXIT — losing the tier's staged shutdown turns
    # this row into a HANG the runner's timeout reddens (plant-verified),
    # and a boot failure fails the run outright (a requested tier is
    # never silently dropped). The STDERR pattern is the row's
    # DISCRIMINATION (review: with only the output pattern, a neutered
    # set_count kept the row green — "a test blind to its own feature"):
    # the boot's VELO_INFO line proves a tier actually booted, which is
    # why the row runs at --log-level info instead of --quiet.
    ("lang_extern_tier_boot",
     ["--log-level", "info", "--print-result", "--extern-schedulers", "2",
      str(EXAMPLES_DIR / "arithmetic.velo")], "",
     [r"^38\.5$"],
     [r"extern tier: booted 2 dedicated schedulers"]),
    # backlog #80 slice 80-1: --file-root end-to-end, through the real CLI
    # flag rather than the unit tests' direct calls into file.c. The fixture
    # tries a relative '..' escape at a file that DEMONSTRABLY EXISTS (this
    # very runner, one directory above the sandboxed root) and reports the
    # refusal; rc stays 0 either way (the .velo handles the IoError itself),
    # so what this row actually PINS is the printed message and its code —
    # an escaped run would print "file-root ESCAPED" instead and still exit
    # 0, so the stdout pattern is the row's whole discrimination. The
    # exhaustive mechanism/escape matrix lives in tests/unit/test_file.c;
    # this is the shape pin that the CLI wiring itself is not lying about.
    ("file_root_escape_refused",
     ["--quiet", "--file-root", str(SYSTEM_TEST_DIR / "fixtures"),
      str(SYSTEM_TEST_DIR / "fixtures" / "file_root_escape.velo")], "",
     [r"^file-root refused: \.\./run_tests\.py 1402$"]),
    # gitea #1495: a MISSING path outside the root answers the same refusal as
    # an existing one (the Windows arm has no unit test; the wine nightly
    # runs this row).
    ("file_root_missing_escape_refused",
     ["--quiet", "--file-root", str(SYSTEM_TEST_DIR / "fixtures"),
      str(SYSTEM_TEST_DIR / "fixtures" / "file_root_missing_escape.velo")], "",
     [r"^file-root missing refused: \.\./no_such_outside_file\.txt 1402$"]),
    # settings.load under --file-root: the implicit system and user files
    # outside the root are skipped like absent ones; a named file outside it
    # (an extra file, the config_file) is still an error.
    ("settings_file_root",
     ["--quiet", "--file-root", str(SYSTEM_TEST_DIR / "fixtures"),
      str(SYSTEM_TEST_DIR / "fixtures" / "settings_file_root.velo")], "",
     [r"^implicit: name dflt$",
      r"^extra: \.\./velo_set_fr_outside\.toml: outside the file root$",
      r"^config: \.\./velo_set_fr_outside\.toml: outside the file root$"]),
    # backlog #80 slice 80-3: the same end-to-end shape, for READDIR — the
    # `ls` command's core surface (velo_file_readdir_rooted) rather than
    # open(). See dir_root_escape.velo's own header for why '..' is a real
    # refusal here rather than an ordinary "not found".
    ("dir_root_escape_refused",
     ["--quiet", "--file-root", str(SYSTEM_TEST_DIR / "fixtures"),
      str(SYSTEM_TEST_DIR / "fixtures" / "dir_root_escape.velo")], "",
     [r"^dir-root refused: 1402$"]),
    # gitea #1506 F4a/F4b/F4c/F5a/T1/F6a/F6b: fs.stat, fs.list_dir, the
    # mutations, the whole-file, whole-tree, temp and path calls under
    # --file-root refuse a path outside the root with SANDBOX (1402) and
    # answer inside it.
    ("fs_stat_root_escape_refused",
     ["--quiet", "--file-root", str(SYSTEM_TEST_DIR / "fixtures"),
      str(SYSTEM_TEST_DIR / "fixtures" / "fs_stat_root_escape.velo")], "",
     [r"^fs-root refused: \.\./run_tests\.py 1402 ErrorKind\.SANDBOX$",
      r"^fs-root inside: FileType\.DIR$",
      r"^fs-root list refused: \.\. 1402$",
      r"^fs-root list inside: True$",
      r"^fs-root make_dir refused: \.\./fs_root_never\.d/x 1402$",
      r"^fs-root rename refused: \.\./fs_root_never_dst 1402$",
      r"^fs-root remove_file refused: \.\./fs_root_never_there 1402$",
      r"^fs-root read_file refused: \.\./run_tests\.py 1402$",
      r"^fs-root read_file inside: True$",
      r"^fs-root write_file refused: \.\./fs_root_never_w 1402$",
      r"^fs-root append_file refused: \.\./fs_root_never_a 1402$",
      r"^fs-root walk refused: \.\. 1402$",
      r"^fs-root glob refused: \.\. 1402$",
      r"^fs-root glob \*\* refused: \.\. 1402$",
      r"^fs-root remove_tree refused: \.\./fs_root_never_tree 1402$",
      r"^fs-root glob inside: True$",
      r"^fs-root make_temp_dir: /tmp 1402$",
      r"^fs-root make_temp_file: /tmp 1402$",
      r"^fs-root make_temp_dir: \.\. 1402$",
      r"^fs-root make_temp_file: \.\. 1402$",
      # make_temp_dir's NOT_DIR tells the root from the cwd; Windows opens
      # a file beneath a file as NOT_FOUND, so make_temp_file may say so.
      r"^fs-root make_temp_dir: ls_fixture/alpha\.txt 1406$",
      r"^fs-root make_temp_file: ls_fixture/alpha\.txt 140[36]$",
      r"^fs-root chmod refused: \.\./fs_root_never_chmod 1402$",
      r"^fs-root resolve refused: \.\. 1402$",
      r"^fs-root resolve inside: /ls_fixture/alpha\.txt$",
      r"^fs-root disk_free refused: \.\. 1402$",
      r"^fs-root disk_free inside: True$",
      r"^fs-root readlink refused: \.\./run_tests\.py 1402$"]),
    # gitea #1506 P1f: an `open` at a park site (a latched program) opens on
    # a helper through the same root check: outside the root 1402, inside
    # it a File. The row runs the VM only and pins the sandbox, not the
    # offload path (an in-place open answers the same; the park itself is
    # test_lang_codegen_file_park's).
    ("open_park_root_escape_refused",
     ["--quiet", "--file-root", str(SYSTEM_TEST_DIR / "fixtures"),
      str(SYSTEM_TEST_DIR / "fixtures" / "open_park_root_escape.velo")], "",
     [r"^open-park refused: \.\./run_tests\.py 1402$",
      r"^open-park inside: True 1$"]),
    # The checker's rewrites round-trip through reflect and reify: a method
    # rewritten onto a prelude helper carries no builtin pin, an assert's
    # condition marker is tolerated, and a lowered `t.sleep(d)` reifies as
    # the park without its qualifier (the `time` module's own task is the
    # fifth). The census gates are nightly; this row runs in every ladder.
    # POSIX-only (MISC_POSIX_ONLY).
    ("ast_roundtrip_rewrites",
     ["--quiet", "--ast-roundtrip",
      str(SYSTEM_TEST_DIR / "fixtures" / "ast_roundtrip_rewrites.velo")], "",
     [], [r"^ast-roundtrip: 5 ok, 0 mismatch, 0 declined, \d+ tolerated, "
          r"0 error$"]),
    # gitea #4: `--param` through the real CLI. A str value is the text as
    # the shell passed it; --emit-c bakes the value into the C; a value that
    # is not exactly one literal of the declared type is refused (exit 1).
    ("param_cli_values",
     ["--quiet", "--param", "n=7", "--param", "label=two \"words\"",
      str(SYSTEM_TEST_DIR / "fixtures" / "param_cli.velo")], "",
     [r"^7$", r'^two "words"$']),
    ("param_cli_emit_c_bakes",
     ["--quiet", "--param", "n=424242", "--emit-c",
      str(SYSTEM_TEST_DIR / "fixtures" / "param_cli.velo")], "",
     [r"\(int64_t\)424242\)"]),
    ("param_cli_injection_refused",
     ["--quiet", "--param", "n=1; print(666)",
      str(SYSTEM_TEST_DIR / "fixtures" / "param_cli.velo")], "",
     [], [r"param_cli\.velo:5:16: error: --param n=1; print\(666\): "
          r"'@param\(\"n\"\)' is declared int"], 1),
    ("param_cli_unknown_refused",
     ["--quiet", "--param", "m=1",
      str(SYSTEM_TEST_DIR / "fixtures" / "param_cli.velo")], "",
     [], [r"error: --param m: the program declares no '@param\(\"m\"\)'"],
     1),
    # A mode that reads no compiled program refuses --param rather than
    # silently ignoring it.
    ("param_cli_query_refused",
     ["--quiet", "--param", "n=1", "--outline",
      str(SYSTEM_TEST_DIR / "fixtures" / "param_cli.velo")], "",
     [], [r"^velo: --param sets a \.velo program's @param"], 1),
    # gitea #13 S1: `velo --test`. A file runs its own @test tasks and its
    # sibling x_test.velo's, each in its own isolating Domain; a failed
    # assert names both sides, a returned error is a failure, a test's own
    # print goes to stderr, and the exit status is 1 when any failed.
    ("test_runner_human",
     ["--quiet", "--test", str(VELO_TEST_FIXTURES / "wordfreq.velo")], "",
     [r"^wordfreq\.fold_strips_edges \.\.\. ok$",
      r"^wordfreq\.fold_fails_on_purpose \.\.\. FAIL$",
      r"wordfreq\.velo:27: ",
      r"^    left:  \"a\"$",
      r"^    right: \"a!\"$",
      r"^wordfreq_test\.top_of_a_line \.\.\. ok$",
      r"^  returned the error #Missing$",
      r'^  returned the error IoError\("velo_test_no_such_file\.txt", \d+\)$',
      r"^3 failed, 2 passed \(5 tests, VM, \d+ ms virtual\)$"],
     [r"^noise from a test$"], 1),
    # --json, a directory: one object per test, then the summary.
    ("test_runner_json",
     ["--quiet", "--test", str(VELO_TEST_FIXTURES), "--json"], "",
     [r'^\{"test":"wordfreq\.fold_strips_edges","vm":"ok","ms":\d+\}$',
      r'^\{"test":"wordfreq\.fold_fails_on_purpose","vm":"fail","ms":\d+,'
      r'"at":"[^"]*wordfreq\.velo:27","text":"[^"]*","left":"\\"a\\"",'
      r'"right":"\\"a!\\""\}$',
      r'^\{"test":"wordfreq_test\.returns_its_error","vm":"fail","ms":\d+,'
      r'"error":"#Missing"\}$',
      r'^\{"summary":\{"tests":5,"failed":3,"diverged":0,"declined":0\}\}$'],
     [r"\A(?![\s\S]*--json has no effect)"], 1),
    # --list with --only: exactly the matching names, nothing run.
    ("test_runner_list_only",
     ["--quiet", "--test", str(VELO_TEST_FIXTURES), "--list", "--only",
      "wordfreq.fold*"], "",
     [r"\Awordfreq\.fold_strips_edges\nwordfreq\.fold_fails_on_purpose\n\Z"]),
    # Outside --test the loader drops every test: the program runs, and its
    # C holds no test (the no-test-in-emitted-C gate).
    ("test_runner_drops_tests_from_a_run",
     ["--quiet", str(VELO_TEST_FIXTURES / "wordfreq.velo")], "",
     [r"\Ahello\n\Z"]),
    ("test_runner_drops_tests_from_emitted_c",
     ["--quiet", "--emit-c", str(VELO_TEST_FIXTURES / "wordfreq.velo")], "",
     [r"\A(?![\s\S]*fold_strips_edges)(?![\s\S]*fold_fails_on_purpose)"
      r"[\s\S]*_fold"]),
    # No module imports a test module; a test takes no parameters.
    ("test_runner_refuses_importing_a_test_module",
     ["--quiet", str(VELO_TEST_REFUSED / "imports_a_test.velo")], "",
     [], [r"imports_a_test\.velo:6:1: error: module 'thing_test' holds "
          r"tests: only `velo --test` runs it, and no module imports it"], 1),
    # A sibling reaches its module's privates dotted too (a call, an error
    # type, an enum's .of, a static method, an error arm), and a test's own
    # name may be private.
    ("test_runner_sibling_dotted_privates",
     ["--quiet", "--test", str(VELO_TEST_DOTTED)], "",
     [r"^m1\._private_test \.\.\. ok$", r"^m1_test\.dotted_call \.\.\. ok$",
      r"^m1_test\.dotted_error \.\.\. ok$",
      r"^m1_test\.dotted_enum_of \.\.\. ok$",
      r"^m1_test\.dotted_static_method \.\.\. ok$",
      r"^m1_test\.dotted_error_arm \.\.\. ok$",
      r"^m1_test\.dotted_refine_of \.\.\. ok$",
      r"^m1_test\.dotted_from_json \.\.\. ok$",
      r"^0 failed, 8 passed \(8 tests, VM, \d+ ms virtual\)$"]),
    # The privilege is a test run's only: run as a program, x_test.velo
    # cannot import x's privates; and under --test only the sibling can.
    ("test_runner_sibling_privates_only_under_test",
     ["--quiet", str(VELO_TEST_REFUSED / "secret_test.velo")], "",
     [], [r"secret_test\.velo:13:17: error: '_secret' is private to module "
          r"'secret'"], 1),
    ("test_runner_sibling_imports_privates_only_under_test",
     ["--quiet", str(VELO_TEST_REFUSED / "from_import" / "secret_test.velo")],
     "",
     [], [r"secret_test\.velo:7:20: error: '_secret' is private to module "
          r"'secret'"], 1),
    ("test_runner_non_sibling_refused",
     ["--quiet", "--test", str(VELO_TEST_REFUSED / "peeker.velo")], "",
     [], [r"peeker\.velo:12:18: error: '_secret' is private to module "
          r"'secret'"], 1),
    ("test_runner_refuses_a_file_named_no_module_name",
     ["--quiet", "--test", str(VELO_TEST_REFUSED / "1st.velo")], "",
     [], [r"^velo: --test: cannot test '.*1st\.velo': its name is no module "
          r"name"], 1),
    ("test_runner_refuses_the_runner_name",
     ["--quiet", "--test", str(VELO_TEST_REFUSED / "velo_test_runner.velo")],
     "",
     [], [r"^velo: --test: '.*velo_test_runner\.velo' is the name the runner "
          r"takes; rename it$"], 1),
    ("test_runner_refuses_a_deadline_that_is_no_duration",
     ["--quiet", "--test", str(VELO_TEST_REFUSED / "bad_deadline.velo")], "",
     [], [r"bad_deadline\.velo:8:7: error: '@test\[deadline=\.\.\.\]' takes "
          r"a duration literal"], 1),
    ("test_runner_refuses_a_zero_deadline",
     ["--quiet", "--test", str(VELO_TEST_REFUSED / "zero_deadline.velo")], "",
     [], [r"zero_deadline\.velo:8:7: error: '@test\[deadline=0ms\]' would "
          r"expire at once"], 1),
    ("test_runner_refuses_a_test_with_a_parameter",
     ["--quiet", "--test", str(VELO_TEST_REFUSED / "bad_shape.velo")], "",
     [], [r"bad_shape\.velo:8:1: error: '@test' on 'takes_a_parameter': a "
          r"test takes no parameters"], 1),
]
# --ast-roundtrip makes its temp file with mkstemps, which Windows lacks.
MISC_POSIX_ONLY = {"ast_roundtrip_rewrites"}


def run_misc_tests(binary_path):
    """Platform-neutral regex rows (see MISC_TEST_CASES). A row's optional
    5th element is a list of STDERR patterns — the log stream routes there,
    so a row asserting a VELO_INFO line (the tier row) declares it apart
    from the stdout patterns rather than loosening every row's matcher. Its
    optional 6th is the exit status the row expects (default 0)."""
    failures = 0
    print(f"\n🧪 Running {len(MISC_TEST_CASES)} misc test cases.\n")
    for row in MISC_TEST_CASES:
        test_name, args, stdin_text, patterns = row[:4]
        if common.TARGET_WINDOWS and test_name in MISC_POSIX_ONLY:
            continue
        err_patterns = row[4] if len(row) > 4 else []
        want_rc = row[5] if len(row) > 5 else 0
        try:
            r = run_capped([binary_path] + args, input=stdin_text,
                               timeout=t(30),
                               empty_ok=test_name in EMPTY_OUTPUT_ROWS,
                               **TEXT_UTF8)
        except subprocess.TimeoutExpired:
            print(f"❌ {test_name} ({timeout_note(30)})")
            failures += 1
            continue
        missing = [p for p in patterns if not re.search(p, r.stdout, re.M)]
        missing += [p for p in err_patterns
                    if not re.search(p, r.stderr, re.M)]
        ok = r.returncode == want_rc and not missing
        print(("✅" if ok else "❌") + f" {test_name}")
        if not ok:
            failures += 1
            print(f"   rc={r.returncode}; missing={missing}; "
                  f"stderr tail: {r.stderr[-200:]}")
    failures += run_hash_seed_rows(binary_path)
    failures += run_macro_purity_rows(binary_path)
    failures += run_macro_memory_rows(binary_path)
    failures += run_macro_template_rows(binary_path)
    return 1 if failures else 0


def run_hash_seed_rows(binary_path):
    """VELO_HASH_SEED (velo/hashkey.h): a malformed value is reported and
    ignored, a valid or empty one is silent; the program runs either way."""
    failures = 0
    for name, value, warns in (("hash_seed_malformed_warns", "abc", True),
                               ("hash_seed_valid_is_silent", "42", False),
                               ("hash_seed_empty_is_unset", "", False)):
        r = run_capped([binary_path, "--version"], timeout=t(30),
                       env={**os.environ, "VELO_HASH_SEED": value},
                       **TEXT_UTF8)
        count_ok = r.stderr.count("VELO_HASH_SEED") == (1 if warns else 0)
        ok = r.returncode == 0 and count_ok
        print(("✅" if ok else "❌") + f" {name}")
        if not ok:
            failures += 1
            print(f"   rc={r.returncode}; stderr tail: {r.stderr[-200:]}")
    failures += run_hash_key_rows(binary_path)
    return failures


def run_hash_key_rows(binary_path):
    """The default hash level is keyed (docs/hash-flooding-design.md): one
    seed gives the same `hash()` values in every run, another seed others,
    and with no seed two runs draw two keys from the OS. VELO_HASH picks the
    level: fast ignores the key, container hashes an int by SipHash (a str
    as process does), a malformed word is reported."""
    env = {k: v for k, v in os.environ.items() if k != "VELO_HASH_SEED"}
    prog = str(SYSTEM_TEST_DIR / "fixtures" / "hash_key.velo")

    env = {k: v for k, v in env.items() if k != "VELO_HASH"}

    def run(seed, level=None, args=()):
        e = dict(env) if seed is None else {**env, "VELO_HASH_SEED": seed}
        if level is not None:
            e["VELO_HASH"] = level
        r = run_capped([binary_path, "--quiet", *args, prog], timeout=t(30),
                       env=e, **TEXT_UTF8)
        return r.stdout if r.returncode == 0 else None

    a, b, c = run("7"), run("7"), run("8")
    u, v = run(None), run(None)
    f7, f8 = run("7", "fast"), run("8", "fast")
    c7, c7b = run("7", "container"), run("7", "container")
    bad = run_capped([binary_path, "--version"], timeout=t(30),
                     env={**env, "VELO_HASH": "bogus"}, **TEXT_UTF8)
    # The options (R202): --hash-seed / --hash give what the variables give,
    # the command line wins over the environment, a malformed value is
    # refused before the run.
    o7 = run(None, args=("--hash-seed=7",))
    of7 = run(None, args=("--hash=fast", "--hash-seed=7"))
    oc7 = run("8", "fast", args=("--hash=container", "--hash-seed=7"))
    refused = [run_capped([binary_path, "--quiet", arg, prog], timeout=t(30),
                          env=env, **TEXT_UTF8)
               for arg in ("--hash=bogus", "--hash-seed=-1")]
    failures = 0
    for name, ok in (("hash_seed_fixes_the_key",
                      a is not None and a == b and a != c),
                     ("hash_key_random_without_a_seed",
                      u is not None and v is not None and u != v),
                     ("hash_level_fast_is_unkeyed",
                      f7 is not None and f7 == f8 and f7 != a),
                     ("hash_level_container_hashes_ints_by_siphash",
                      None not in (a, c7) and c7 == c7b and c7 != a
                      and c7.split()[0] == a.split()[0]),
                     ("hash_level_malformed_warns",
                      bad.returncode == 0
                      and bad.stderr.count("VELO_HASH ") == 1),
                     ("hash_seed_option_fixes_the_key",
                      o7 is not None and o7 == a),
                     ("hash_option_picks_the_level",
                      of7 is not None and of7 == f7),
                     ("hash_options_win_over_the_environment",
                      oc7 is not None and oc7 == c7),
                     ("hash_options_malformed_are_refused",
                      all(r.returncode != 0 and "invalid value for --hash"
                          in r.stderr and r.stdout == "" for r in refused))):
        print(("✅" if ok else "❌") + f" {name}")
        if not ok:
            failures += 1
            print(f"   seeded={a!r} {b!r} {c!r}; unseeded={u!r} {v!r}; "
                  f"fast={f7!r} {f8!r}; container={c7!r} {c7b!r}; "
                  f"options={o7!r} {of7!r} {oc7!r}")
    return failures


# (name, module_path (relative to the repo root), prog_args, want_rc, want_err)
# gitea #271: audits the velo-written shell tools directly named in the issue
# ("shell tools should return non-zero on error") by running each module's
# own `main` as an ordinary program (the CLI's exit status is always main's
# own masked result now, unconditionally, so this needs no --print-result) —
# a positive AND a negative row per tool, so a fix that makes everything
# exit 1 unconditionally would be caught too.
MODULE_EXIT_STATUS_TEST_CASES = [
    ("ls_nonzero_on_bad_path", "modules/ls/ls.velo",
     ["/velo_shell_test_no_such_dir_xyz"], 1, "No such file or directory"),
    ("ls_zero_on_success", "modules/ls/ls.velo", ["."], 0, None),
    ("cd_nonzero_on_bad_path", "modules/cd/cd.velo",
     ["/velo_shell_test_no_such_dir_xyz"], 1, "No such file or directory"),
    ("cd_zero_on_success", "modules/cd/cd.velo", ["."], 0, None),
    ("ping_nonzero_on_bad_usage", "modules/ping/ping.velo", [], 1,
     "usage: ping"),
    ("ping_nonzero_on_connection_failed", "modules/ping/ping.velo",
     ["127.0.0.1", "1"], 1, "connection failed"),
    ("cat_nonzero_on_bad_option", "modules/cat/cat.velo", ["--bad"], 1,
     "cat: unknown option '--bad'"),
    ("head_nonzero_on_bad_option", "modules/head/head.velo", ["--bad"], 1,
     "head: unknown option '--bad'"),
    ("tail_nonzero_on_bad_option", "modules/tail/tail.velo", ["--bad"], 1,
     "tail: unknown option '--bad'"),
    ("wc_nonzero_on_bad_option", "modules/wc/wc.velo", ["--bad"], 1,
     "wc: unknown option '--bad'"),
]


def run_module_exit_status_tests(binary_path):
    """The exit-status half of gitea #271's shell-tool audit (item 4): each
    velo-written shell command's own `main` must return non-zero on an
    error path and 0 on success — a convention module_command_run never
    enforced (it only reads the driver's completion status, never the
    task's own result), so nothing else surfaces a violation. The exit
    status is the caller's ordinary signal, so a tool returning 0
    unconditionally is a bug."""
    root = Path(__file__).resolve().parents[3]
    failures = 0
    print(f"\n🚦 Running {len(MODULE_EXIT_STATUS_TEST_CASES)} module "
          "exit-status test cases.\n")
    for name, mod_path, prog_args, want_rc, want_err in \
            MODULE_EXIT_STATUS_TEST_CASES:
        cmd = [binary_path, "--quiet", str(root / mod_path)] + prog_args
        try:
            r = run_capped(cmd, **TEXT_UTF8, timeout=t(10),
                           empty_ok=name in EMPTY_OUTPUT_ROWS)
        except subprocess.TimeoutExpired:
            print(f"❌ {name} ({timeout_note(10)})")
            failures += 1
            continue
        ok = r.returncode == want_rc and (
            want_err is None or want_err in r.stdout + r.stderr)
        print(("✅" if ok else "❌") + f" {name}")
        if not ok:
            failures += 1
            print(f"   rc={r.returncode} (want {want_rc}); "
                  f"stdout+stderr: {(r.stdout + r.stderr)[-200:]!r}")
    print(f"\n📊 Module exit-status Summary: "
          f"{len(MODULE_EXIT_STATUS_TEST_CASES) - failures} passed, "
          f"{failures} failed.")
    return 1 if failures else 0


def run_module_fault_test(binary_path, cc, include):
    """A module that faults, black-box through the shell (gitea #201): its
    output reaches stdout, the fault's own line stderr once, and the shell
    keeps running. The module is a plugin named `date`, which takes that shell row
    (tests/system/fixtures/fault_module/date.velo)."""
    if common.TARGET_WINDOWS:
        print("\n💥 Skipping module fault test on Windows (a plugin .so is "
              "POSIX-only).\n")
        return 0
    if not cc or not include:
        print("\n💥 module fault test skipped (no --cc/--include).\n")
        return 0
    print("\n💥 Running the module fault test.\n")
    fixture = SYSTEM_TEST_DIR / "fixtures" / "fault_module" / "date.velo"
    with tempfile.TemporaryDirectory() as tmp:
        unit = Path(tmp) / "date.c"
        plugins = Path(tmp) / "plugins"
        plugins.mkdir()
        try:
            emit = run_capped(_caged([binary_path, "--quiet", "--emit-module",
                                      str(fixture)]),
                              **TEXT_UTF8, timeout=t(30), **_mem_capped())
            if emit.returncode != 0:
                print(f"❌ module_fault: emit rc={emit.returncode}: "
                      f"{emit.stderr[-300:]!r}")
                return 1
            unit.write_text(emit.stdout, encoding="utf-8")
            built = run_capped(
                _caged([cc] + _load_codegen_cflags()
                       # ld64 refuses the velo_* a plugin leaves for
                       # the host to supply unless told to look them up at
                       # load (ELF allows it by default).
                       + (["-undefined", "dynamic_lookup"]
                          if sys.platform == "darwin" else [])
                       + ["-shared", "-fPIC", "-DVELO_MODULE_SHARED",
                          "-I", include, str(unit), "-o",
                          str(plugins / "libfault.so")]),
                **TEXT_UTF8, timeout=t(120), **_mem_capped())
            if built.returncode != 0:
                print(f"❌ module_fault: cc rc={built.returncode}: "
                      f"{built.stderr[-300:]!r}")
                return 1
            r = run_capped(_caged([binary_path, "--shell", "--quiet",
                                   "--plugin-dir", str(plugins)]),
                           input="date\necho still running\nexit\n",
                           **TEXT_UTF8, timeout=t(10), **_mem_capped())
        except subprocess.TimeoutExpired:
            print(f"❌ module_fault ({timeout_note(10)})")
            return 1
    # The module stage's own output is stdout's, its fault line the line's
    # stderr, once.
    fault = r"^velo: date\.velo:\d+:\d+: runtime error: division by zero$"
    missing = missing_patterns(r.stdout, [
        r"before the fault\n", r"still running$"])
    missing += missing_patterns(r.stderr, [fault])
    ok = (r.returncode == 0 and not missing
          and r.stderr.count("runtime error") == 1)
    print(("✅" if ok else "❌") + " module_fault")
    if not ok:
        print(f"   rc={r.returncode}; missing={missing}; "
              f"stdout: {r.stdout[-300:]!r}; stderr: {r.stderr[-200:]!r}")
    return 0 if ok else 1


def run_shell_tests(binary_path):
    """Black-box tests of the interactive --shell, with heuristic matching."""
    if common.TARGET_WINDOWS:
        print("\n🐚 Skipping shell system tests on Windows "
              "(their rows name POSIX paths; shell_pipes has the REPL's).\n")
        return 0

    passed = 0
    failed = 0

    print(f"\n🐚 Running {len(SHELL_TEST_CASES)} shell system test cases.\n")

    for row in SHELL_TEST_CASES:
        test_name, args, stdin_text, patterns = row[:4]
        err_patterns = row[4] if len(row) > 4 else []
        print(f"🏃 Running [{test_name}]...")

        cmd = [binary_path] + args
        try:
            result = run_capped(
                cmd, input=stdin_text, **TEXT_UTF8, timeout=t(5)
            )
        except subprocess.TimeoutExpired:
            print(f"❌ FAIL: {test_name} ({timeout_note(5)} — shell did not "
                  "exit)")
            failed += 1
            print("-" * 40)
            continue

        errors = []
        want = row[5] if len(row) > 5 else 0
        if result.returncode != want:
            errors.append(f"Expected exit code {want}, got {result.returncode}")
            if result.stderr:
                errors.append(f"Stderr: {result.stderr.strip()}")

        missing = missing_patterns(result.stdout, patterns)
        if missing:
            errors.append(
                "Missing expected patterns:\n"
                + "\n".join(f"  /{p}/" for p in missing)
                + f"\n--- Got (stdout) ---\n{result.stdout.strip()}"
            )
        missing_err = missing_patterns(result.stderr, err_patterns)
        if missing_err:
            errors.append(
                "Missing expected stderr patterns:\n"
                + "\n".join(f"  /{p}/" for p in missing_err)
                + f"\n--- Got (stderr) ---\n{result.stderr.strip()}"
            )

        if not errors:
            print(f"✅ PASS: {test_name}")
            passed += 1
        else:
            print(f"❌ FAIL: {test_name}")
            for err in errors:
                print(f"   -> {err}")
            failed += 1

        print("-" * 40)

    print(f"\n📊 Shell Test Summary: {passed} passed, {failed} failed.")
    return 0 if failed == 0 else 1


# Non-interactive `velo <script.velosh>` scenarios. The runner asserts both that
# required token regexes appear and that forbidden ones are absent (so we can
# prove '#' comments are skipped — never dispatched as "command not found" — and
# that `exit` halts the script). Matching is against stdout+stderr combined.
# (name, script_file, args, required_regexes, forbidden_regexes, expect_returncode)
SCRIPT_TEST_CASES = [
    ("script_runs_and_skips_comments", "demo.velosh", ["--quiet"],
     [r"Velo version \d+\.\d+\.\d+", r"hello from velo", r"\bversion\b"],
     [r"command not found", r"this line must never run"], 0),
    ("script_comments_only_is_noop", "comments_only.velosh", ["--quiet"],
     [], [r"command not found", r"Velo version"], 0),
    ("script_devices", "devices.velosh", ["--quiet"],
     [r"urandom=0", r"random=0", "\x00{5}after"], [r"gone"], 0),
    ("script_bad_extension_errors", "not_a_script.txt", ["--quiet"],
     [r"not a Velo script"], [], 1),
]


def run_script_tests(binary_path):
    """Black-box tests of `velo <script.velosh>` non-interactive script mode."""
    passed = 0
    failed = 0

    print(f"\n📜 Running {len(SCRIPT_TEST_CASES)} script system test cases.\n")

    for name, script_file, args, required, forbidden, expect_rc in \
            SCRIPT_TEST_CASES:
        print(f"🏃 Running [{name}]...")

        cmd = [binary_path] + args + [str(SCRIPT_DIR / script_file)]
        try:
            result = run_capped(
                cmd, **TEXT_UTF8, timeout=t(5),
                empty_ok=name in EMPTY_OUTPUT_ROWS
            )
        except subprocess.TimeoutExpired:
            print(f"❌ FAIL: {name} ({timeout_note(5)})")
            failed += 1
            print("-" * 40)
            continue

        combined = result.stdout + result.stderr
        errors = []

        if result.returncode != expect_rc:
            errors.append(
                f"Expected exit code {expect_rc}, got {result.returncode}"
            )

        missing = missing_patterns(combined, required)
        if missing:
            errors.append(
                "Missing expected patterns:\n"
                + "\n".join(f"  /{p}/" for p in missing)
            )

        present = [p for p in forbidden
                   if re.search(p, combined, re.MULTILINE)]
        if present:
            errors.append(
                "Forbidden patterns present:\n"
                + "\n".join(f"  /{p}/" for p in present)
            )

        if not errors:
            print(f"✅ PASS: {name}")
            passed += 1
        else:
            print(f"❌ FAIL: {name}")
            for err in errors:
                print(f"   -> {err}")
            print(f"--- Got (stdout+stderr) ---\n{combined.strip()}")
            failed += 1

        print("-" * 40)

    print(f"\n📊 Script Test Summary: {passed} passed, {failed} failed.")
    return 0 if failed == 0 else 1


def run_head_stdin_streaming_test(binary_path):
    """gitea #288: `head` must stop reading after the N lines it needs, not
    after the whole input.

    The old `process_file` macro (`modules/head/head.velo`) computed
    `lines(file)[0:n]` -- `lines()` reads the File's ENTIRE input into one
    list before the `[0:n]` slice ever runs, so `yes | head -n 3` never
    terminated (`yes` never reaches EOF) and grew memory without bound
    (reproduced by hand via `tools/teeth_run.sh` against the pre-fix
    `head.velo`: an 8G memory cage killed the run within seconds). The fix
    is a `for line in file: ... break` loop over the already-lazy File
    iterator (ITER-FILE, gitea #72/DEC-ITER-4), so it must finish almost
    immediately even fed a genuinely endless producer.

    `head`'s own `stdin()` call binds the PROCESS's real fd 0 -- the same fd
    the interactive `--shell` REPL reads its OWN command lines from, so
    piping an endless producer through `--shell`'s stdin would feed `yes`'s
    output to the REPL's command parser, not to `head`. Driving `head`
    through a NON-interactive `.velosh` SCRIPT (`run_script`, gitea
    #269/#270 — read from a FILE, not from stdin) sidesteps that: fd 0 stays
    completely free for `head`'s own read, and `yes`'s stdout is piped
    straight into it.
    """
    if common.TARGET_WINDOWS:
        print("\n🐇 Skipping head/stdin streaming test on Windows "
              "(no `yes`, and --shell's POSIX-only server is what the "
              "builtin commands run under there).\n")
        return 0

    yes_bin = shutil.which("yes")
    if yes_bin is None:
        print("\n🐇 head/stdin streaming test skipped (no `yes` on PATH, "
              "not failed).\n")
        return 0

    print("\n🐇 Running head/stdin streaming (gitea #288) system test.\n")
    binary_path = str(Path(binary_path).resolve())
    script = SCRIPT_DIR / "head_stdin_n3.velosh"
    name = "head_stdin_endless_producer_finishes_bounded"
    bound = 10

    yes_proc = subprocess.Popen([yes_bin], stdout=subprocess.PIPE)

    failed = 0
    start = time.monotonic()
    try:
        # Captured through run_capped like every other row (gitea #656): a
        # `head` that never stops reading would otherwise stream `yes` into
        # this process for the whole timeout.
        r = run_capped([binary_path, str(script)], stdin=yes_proc.stdout,
                       timeout=t(bound), **TEXT_UTF8)
        elapsed = time.monotonic() - start
        out, err = r.stdout, r.stderr
        lines = out.strip("\n").splitlines()
        errors = []
        if r.returncode != 0:
            errors.append(f"exit {r.returncode} (want 0)")
        if lines != ["y", "y", "y"]:
            errors.append(f"expected exactly 3 'y' lines, got {lines!r}")
        ok = not errors
        print(("✅" if ok else "❌") + f" {name} ({elapsed:.2f}s)")
        if not ok:
            failed = 1
            for e in errors:
                print(f"   -> {e}")
            print(f"   --- stdout ---\n{out.strip()}")
            print(f"   --- stderr ---\n{err.strip()}")
    except subprocess.TimeoutExpired:
        print(f"❌ {name} ({timeout_note(bound)} — head read past its "
              "N lines)")
        failed = 1
    finally:
        # This process's own copy of the pipe's read end must close too, or
        # `yes` never sees EOF/SIGPIPE once velo has exited -- it would block
        # on the full pipe forever. run_capped has returned (velo is gone), so
        # the close is the earliest point it can happen; the kill is the belt.
        yes_proc.stdout.close()
        if yes_proc.poll() is None:
            yes_proc.kill()
            yes_proc.wait()

    print(f"\n📊 head/stdin Streaming Test Summary: "
          f"{1 - failed} passed, {failed} failed.")
    return 0 if failed == 0 else 1


def run_wc_stdin_chunks_test(binary_path):
    """`wc` over a piped stdin (gitea #298): `read(f, n)` streams the input in
    fixed chunks, so the counts must survive every chunk boundary.

    The input is ~2.4 MB (far past the 64 KiB chunk) and its units are 7 and
    20 bytes, neither dividing 65536, so words and a multi-byte character
    straddle chunk boundaries. The expected figures are computed here from
    the bytes (newlines, whitespace-split words, byte length), which is what
    GNU `wc` reports for this input. The flat peak-RSS bound lives in
    tests/rss/read_chunk_stdin.velo (`scoped_pools_rss`).
    """
    if common.TARGET_WINDOWS:
        print("\n🐇 Skipping wc/stdin chunk test on Windows (the builtin "
              "commands run under --shell's POSIX-only server there).\n")
        return 0

    print("\n🐇 Running wc/stdin chunked-read (gitea #298) system test.\n")
    binary_path = str(Path(binary_path).resolve())
    script = SCRIPT_DIR / "wc_stdin.velosh"
    name = "wc_stdin_chunks_match_counted_bytes"
    data = (b"abcdef\n" * 150000
            + "caf\u00e9 na\u00efve  r\u00e9sum\u00e9\n".encode() * 60000
            + b"no trailing newline")
    nl = data.count(b"\n")
    want = f"{nl} {len(data.split())} {len(data)}"
    failed = 0
    start = time.monotonic()
    try:
        r = run_capped([binary_path, str(script)], input=data,
                       timeout=t(120))
    except subprocess.TimeoutExpired:
        print(f"❌ {name} ({timeout_note(120)})")
        return 1
    elapsed = time.monotonic() - start
    got = r.stdout.decode("utf-8", "replace").split()
    errors = []
    if r.returncode != 0:
        errors.append(f"exit {r.returncode} (want 0)")
    if " ".join(got[:3]) != want:
        errors.append(f"counts {got[:3]!r}, want {want!r}")
    ok = not errors
    print(("✅" if ok else "❌") + f" {name} ({elapsed:.2f}s)")
    if not ok:
        failed = 1
        for e in errors:
            print(f"   -> {e}")
        print(f"   --- stderr ---\n{r.stderr.decode('utf-8', 'replace').strip()}")
    print(f"\n📊 wc/stdin Chunk Test Summary: "
          f"{1 - failed} passed, {failed} failed.")
    return 0 if failed == 0 else 1


def _run_subprocess_windows_row(binary_path):
    """The module on CreateProcess: the stream pumps, the exit status, a
    missing program. Relative path: a Windows run needs no POSIX one."""
    print("\n🐇 Running subprocess (gitea #266) Windows row.\n")
    binary_path = str(Path(binary_path).resolve())
    prog = Path("subprocess_windows_row.velo")
    prog.write_text('"""m"""\nimport subprocess\n\n'
                    'task main() -> int ! IoError:\n'
                    '    """d"""\n'
                    '    c = subprocess.run(["cmd", "/c", "more & exit 4"],'
                    ' "typed\\n") !\n'
                    '    match c.status:\n'
                    '        case subprocess.Exited(code):\n'
                    '            print(code)\n'
                    '        case subprocess.Signaled(signal):\n'
                    '            print("signal", signal)\n'
                    '    print("typed" in c.stdout)\n'
                    '    r = subprocess.call(["velo-no-such-program"])\n'
                    '    match r:\n'
                    '        case IoError(path, code):\n'
                    '            print(path, code)\n'
                    '        case s:\n'
                    '            print("unreachable", s)\n'
                    '    return 0\n')
    try:
        r = run_capped([binary_path, "--quiet", str(prog)], timeout=t(120),
                       **TEXT_UTF8)
    finally:
        prog.unlink()
    want = ["4", "True", "velo-no-such-program 1901"]
    got = [line.strip() for line in r.stdout.splitlines()]
    if r.returncode != 0 or got != want:
        print(f"  FAILED: subprocess_windows_row {got!r} {r.stderr}")
        return 1
    print("  ok: subprocess_windows_row")
    return 0


def run_subprocess_tests(binary_path, have_ffi=True):
    """`subprocess` behaviour no parity case can see (gitea #266): the sandbox
    refuses a child, a child dies with the task that owns it, and a program
    that binds nothing asks for no launcher.
    """
    if common.TARGET_WINDOWS:
        return _run_subprocess_windows_row(binary_path)
    print("\n🐇 Running subprocess (gitea #266) system tests.\n")
    binary_path = str(Path(binary_path).resolve())
    failed = 0

    def check(name, ok, detail=""):
        nonlocal failed
        print(f"  {'ok' if ok else 'FAILED'}: {name} {detail if not ok else ''}")
        failed += 0 if ok else 1

    with tempfile.TemporaryDirectory() as tmp:
        prog = Path(tmp) / "spawns.velo"
        prog.write_text('"""m"""\nimport subprocess\n\n'
                        'task main() -> int ! IoError:\n'
                        '    """d"""\n'
                        '    subprocess.call(["true"]) !\n'
                        '    return 0\n')
        r = run_capped([binary_path, "--quiet", "--file-root", tmp, str(prog)],
                       timeout=t(60), **TEXT_UTF8)
        check("subprocess_refused_under_file_root",
              r.returncode != 0 and "IoError" in r.stderr, r.stderr)

        r = run_capped([binary_path, "--quiet", str(prog)], timeout=t(60),
                       env={**os.environ, "VELO_FILE_ROOT": tmp}, **TEXT_UTF8)
        check("subprocess_refused_under_the_root_variable",
              r.returncode != 0 and "IoError" in r.stderr, r.stderr)

        # The owner ends while main runs on: `gone` is printed only if the
        # command died of that, not of the process's exit. The rows read the
        # spawn table through an `@extern` of their own, so the VM needs
        # libffi for them; the module itself does not.
        if not have_ffi:
            print("  (the two owner rows skipped: no libffi on the VM)")
        for name, body in () if not have_ffi else (
                ("subprocess_child_dies_with_its_spawned_owner", """
task owner(pidfile: str, ready: Chan[int]) -> None ! IoError:
    \"\"\"d\"\"\"
    p = subprocess.start(["sh", "-c", "echo $$ > " + pidfile + "; echo up; exec sleep 300"]) !
    line: str = sock_read(p.stdout, 16) !
    send(ready, 1)
    return None
"""),
                ("subprocess_child_dies_with_a_cancelled_run", """
task owner(pidfile: str, ready: Chan[int]) -> None ! IoError:
    \"\"\"d\"\"\"
    send(ready, 1)
    c = subprocess.run(["sh", "-c", "echo $$ > " + pidfile + "; exec sleep 300"]) !
    return None
""")):
            src = Path(tmp) / f"{name}.velo"
            pidfile = Path(tmp) / f"{name}.pid"
            src.write_text('"""m"""\nimport subprocess\nimport time\n' + """
@extern[header="velo/subprocess.h", name="velo_subprocess_new"]
task probe_new() -> int
""" + body + """
task check_gone(pidfile: str) -> int ! IoError:
    \"\"\"Asks until the command in the file has gone.\"\"\"
    mut k: int = 0
    while k < 1000:
        match subprocess.call(["sh", "-c", "test -s " + pidfile + " && ! kill -0 $(cat " + pidfile + ")"]) !:
            case subprocess.Exited(code):
                if code == 0:
                    return 0
        time.sleep(10)
        k = k + 1
    return 1

task main() -> int ! IoError:
    \"\"\"d\"\"\"
    ready: Chan[int] = Chan(1)
    with Domain(500ms, isolate=True) as d:
        _ = spawn owner("%s", ready) inside d
        got: int = recv(ready)
    print(probe_new() %% 4294967296)
    print("gone" if check_gone("%s") ! == 0 else "alive")
    return 0
""" % (pidfile, pidfile))
            r = run_capped([binary_path, "--quiet", str(src)], timeout=t(60),
                           **TEXT_UTF8)
            # 0: the slot (the id's low 32 bits) is free again, whichever way the
            # owner ended.
            check(name, r.stdout.split() == ["0", "gone"], r.stdout + r.stderr)
            if pidfile.exists() and "gone" not in r.stdout:
                try:
                    os.kill(int(pidfile.read_text().strip()), 9)
                except (ValueError, ProcessLookupError):
                    pass

        # A double free of a spawn id closes another task's descriptors: the
        # `call`s fail after freeing theirs, beside `run`s that reuse the ids.
        race = Path(tmp) / "id_race.velo"
        race.write_text("""\"\"\"m\"\"\"
import subprocess

task failing() -> int:
    \"\"\"d\"\"\"
    for i in range(200):
        r = subprocess.call(["velo-no-such-program"])
        match r:
            case IoError(path, code):
                pass
            case s:
                return 1
    return 0

task running() -> int:
    \"\"\"d\"\"\"
    mut bad: int = 0
    for i in range(200):
        r = subprocess.run(["true"])
        match r:
            case IoError(path, code):
                bad = bad + 1
            case c:
                if not subprocess.ok(c):
                    bad = bad + 1
    return bad

task cancelled() -> int:
    \"\"\"A run cut off while it parks must not free its id again.\"\"\"
    for i in range(40):
        with Domain(5ms, isolate=True) as d:
            _ = spawn subprocess.run(["sleep", "5"]) inside d
    return 0

task main() -> int:
    \"\"\"d\"\"\"
    mut total: int = 0
    with Domain() as d:
        f = spawn cancelled() inside d
        a = spawn failing() inside d
        b = spawn failing() inside d
        c = spawn running() inside d
        e = spawn running() inside d
        w: int = await a
        x: int = await b
        y: int = await c
        z: int = await e
        v: int = await f
        total = v + w + x + y + z
    print(total)
    return 0
""")
        r = run_capped([binary_path, "--quiet", "--cores", "4", str(race)],
                       timeout=t(120), **TEXT_UTF8)
        check("subprocess_ids_are_freed_once", r.stdout.strip() == "0",
              r.stdout + r.stderr)

        plain = Path(tmp) / "plain.velo"
        plain.write_text('"""m"""\n\ntask main() -> int:\n    """d"""\n'
                         '    return 0\n')
        for name, src, want in (
                ("subprocess_bound_asks_for_a_launcher", prog, True),
                ("subprocess_unbound_asks_for_none", plain, False)):
            r = run_capped([binary_path, "--quiet", "--emit-c", str(src)],
                           timeout=t(60), **TEXT_UTF8)
            check(name, ("#define VELO_CG_MAIN_SUBPROCESS" in r.stdout) == want)
    return 1 if failed else 0


def run_read_chunk_cancel_test(binary_path):
    """A task parked in `read(f, n)` on a SILENT stdin is cancelled by its
    Domain deadline and runs its `defer` (gitea #298). The VM parks there under
    the pipe latch, and the cancel plan must count the two-argument `read` as
    a park position (typecheck_defer.c, dw_is_file_io_call). The fixture names
    `pipe` for that latch: without it a read waits in place on both backends
    and no deadline reaches it. The pipe is held open (a `sleep` producer that writes nothing),
    so the read really waits for the deadline.
    """
    if common.TARGET_WINDOWS:
        print("\n🐇 Skipping read(f, n) cancel test on Windows (a Windows "
              "read cannot park).\n")
        return 0
    sleep_bin = shutil.which("sleep")
    if sleep_bin is None:
        print("\n🐇 read(f, n) cancel test skipped (no `sleep`).\n")
        return 0

    print("\n🐇 Running read(f, n) cancel (gitea #298) system test.\n")
    binary_path = str(Path(binary_path).resolve())
    name = "read_chunk_parked_task_runs_defer_on_cancel"
    prod = subprocess.Popen([sleep_bin, "20"], stdout=subprocess.PIPE)
    failed = 0
    try:
        r = run_capped([binary_path, "--quiet",
                        str(SCRIPT_DIR / "read_chunk_cancel.velo")],
                       stdin=prod.stdout, timeout=t(15), **TEXT_UTF8)
        ok = r.returncode == 0 and r.stdout.split() == ["unwound", "joined"]
        print(("✅" if ok else "❌") + f" {name}")
        if not ok:
            failed = 1
            print(f"   -> exit {r.returncode}, stdout {r.stdout!r}")
            print(f"   --- stderr ---\n{r.stderr.strip()}")
    except subprocess.TimeoutExpired:
        print(f"❌ {name} ({timeout_note(15)})")
        failed = 1
    finally:
        prod.stdout.close()
        if prod.poll() is None:
            prod.kill()
            prod.wait()
    return failed


# gitea #289: `velo` stops parsing its OWN options at the first positional
# (the script path); main.c must not re-scan the WHOLE argv for
# -v/--version independently of that boundary, or a program's own
# -v/--version (anywhere after its path) is swallowed by velo's version
# banner and the program never runs. This
# fixture just echoes every argument it receives, one per line, so a case
# below can tell "the program ran and got exactly these args" apart from
# "velo intercepted something before the program ever started".
#
# Deliberately `main(args: List[str])` (gitea #125), NOT `from sys import
# args()` -- the two are documented as the identical recorded argv, but
# `sys.args()` is @extern-based (sys.velo: it needs libffi on the VM; see
# that module's header), while `main`'s own parameter is built by the driver
# with no @extern call on either backend. Under the wine gate (#244),
# `build-win/` has no libffi cross-built (CLAUDE.md's Windows FFI note), so
# the `sys.args()` form failed EVERY row that actually ran this fixture with
# "runtime error: @extern is not executable: this build has no libffi" --
# not a positional-boundary bug at all, and this test has nothing to do with
# FFI. `main(args: List[str])` runs on every build config, FFI or not, and
# is exactly what run_cli_positional_tests below needs: proof the program
# itself received these args.
ARGV_ECHO_FIXTURE = (
    '"""echo args (gitea #289 CLI positional-boundary pin)."""\n'
    "\n"
    "task main(args: List[str]) -> int:\n"
    '    """print every argument the program received, one per line."""\n'
    "    for a in args:\n"
    "        print(a)\n"
    "    return 0\n"
)

# (name, velo_args_before_script, script_args_after, required_regexes,
#  forbidden_regexes, expect_rc). `{fixture}` in either arg list is replaced
# with the temp fixture's real path.
CLI_POSITIONAL_TEST_CASES = [
    # THE BUG ITSELF: the program's own -v must reach it, not be read as
    # velo's --version. A "Velo version ..." banner and exit 0
    # without running the fixture is the failure.
    ("cli_script_own_dash_v_reaches_program", ["--quiet"], ["{fixture}", "-v"],
     [r"^-v$"], [r"Velo version"], 0),
    ("cli_script_own_long_version_reaches_program", ["--quiet"],
     ["{fixture}", "--version"], [r"^--version$"], [r"Velo version"], 0),
    # The control: velo's OWN -v/--version, BEFORE the script path, still
    # prints the banner and never reaches the program at all.
    ("cli_dash_v_before_script_prints_velo_version", ["-v"], ["{fixture}"],
     [r"^Velo version \d+\.\d+\.\d+$"], [r"^-v$"], 0),
    ("cli_long_version_before_script_prints_velo_version", ["--version"],
     ["{fixture}"], [r"^Velo version \d+\.\d+\.\d+$"], [r"^--version$"], 0),
    # An ordinary velo option before the script is unaffected by the fix —
    # only the swallowing of a script's OWN -v/--version changed.
    ("cli_log_level_before_script_still_works",
     ["--quiet", "--log-level", "debug"], ["{fixture}", "hello"],
     [r"^hello$"], [], 0),
    # `--` explicitly ends velo's own options: everything after it, including
    # a flag-shaped token, is the program's — here proving a script's `-v`
    # survives even when named right after the terminator.
    ("cli_double_dash_terminator", ["--quiet", "--"],
     ["{fixture}", "-v", "extra"], [r"^-v$", r"^extra$"], [r"Velo version"],
     0),
]


def run_cli_positional_tests(binary_path):
    """Black-box pins for the velo-vs-program CLI argument boundary
    (gitea #289): everything after the script path is the PROGRAM's, never
    re-interpreted as one of velo's own options."""
    binary_path = str(Path(binary_path).resolve())
    tmpdir = common.mkdtemp()
    fixture = os.path.join(tmpdir, "argv_echo.velo")
    with open(fixture, "w", encoding="utf-8") as f:
        f.write(ARGV_ECHO_FIXTURE)

    passed = 0
    failed = 0
    print(f"\n🧷 Running {len(CLI_POSITIONAL_TEST_CASES)} CLI "
          "positional-boundary system test cases.\n")

    for name, before, after, required, forbidden, expect_rc in \
            CLI_POSITIONAL_TEST_CASES:
        print(f"🏃 Running [{name}]...")
        sub = lambda lst: [a.replace("{fixture}", fixture) for a in lst]
        cmd = [binary_path] + sub(before) + sub(after)
        try:
            result = run_capped(
                cmd, **TEXT_UTF8, timeout=t(5)
            )
        except subprocess.TimeoutExpired:
            print(f"❌ FAIL: {name} ({timeout_note(5)})")
            failed += 1
            print("-" * 40)
            continue

        combined = result.stdout + result.stderr
        errors = []

        if result.returncode != expect_rc:
            errors.append(
                f"Expected exit code {expect_rc}, got {result.returncode}"
            )

        missing = missing_patterns(result.stdout, required)
        if missing:
            errors.append(
                "Missing expected patterns:\n"
                + "\n".join(f"  /{p}/" for p in missing)
            )

        present = [p for p in forbidden
                   if re.search(p, combined, re.MULTILINE)]
        if present:
            errors.append(
                "Forbidden patterns present:\n"
                + "\n".join(f"  /{p}/" for p in present)
            )

        if not errors:
            print(f"✅ PASS: {name}")
            passed += 1
        else:
            print(f"❌ FAIL: {name}")
            for err in errors:
                print(f"   -> {err}")
            print(f"--- Got (stdout+stderr) ---\n{combined.strip()}")
            failed += 1

        print("-" * 40)

    shutil.rmtree(tmpdir, ignore_errors=True)
    print(f"\n📊 CLI Positional-Boundary Test Summary: {passed} passed, "
          f"{failed} failed.")
    return 0 if failed == 0 else 1


def run_system_tests(binary_path):
    """Run system tests for log level and log file argument passing."""
    if not Path(binary_path).exists():
        print(f"❌ Error: Binary not found at {binary_path}")
        sys.exit(1)

    passed = 0
    failed = 0

    # Define test cases: (name, args, expected_file, test_type)
    # test_type: "stdout" = compare stdout, "stderr" = compare stderr, "file" = compare file contents
    test_cases = [
        # No --log-file: these two encode the DEFAULT destination, which is
        # stderr — diagnostics must not be interleaved into the program's own
        # stdout (backlog #70; the default was "stdout" and produced a phantom
        # parity DIVERGE on examples/nqueens.velo, where a watchdog warning
        # landed in the output being compared). The explicit-destination rows
        # below are unaffected and pin that --log-file still overrides.
        ("debug_level", ["--log-level", "debug"], "debug_output.txt", "stderr"),
        ("warning_level", ["--log-level", "warning"], "warning_output.txt", "stderr"),
        ("log_file_debug", ["--log-level", "debug", "--log-file"], "debug_output.txt", "file"),
        ("log_file_warning", ["--log-level", "warning", "--log-file"], "warning_output.txt", "file"),
        ("log_file_stdout", ["--log-level", "debug", "--log-file", "stdout"], "debug_output.txt", "stdout"),
        ("log_file_stderr", ["--log-level", "debug", "--log-file", "stderr"], "debug_output.txt", "stderr"),
    ]

    print(f"🤖 Running {len(test_cases)} system test cases.\n")

    for test_name, args, expected_file, test_type in test_cases:
        print(f"🏃 Running [{test_name}]...")

        # Create a temporary file for file-based tests
        temp_file = None
        if test_type == "file":
            temp_file = tempfile.NamedTemporaryFile(mode='w', delete=False, suffix='.log')
            temp_file.close()
            # Replace placeholder with actual temp file path
            args = args + [temp_file.name]

        # Build command: binary + args
        cmd = [binary_path] + args

        # Execute the binary
        try:
            result = run_capped(
                cmd, **TEXT_UTF8, timeout=t(5),
                empty_ok=test_name in EMPTY_OUTPUT_ROWS
            )
        except subprocess.TimeoutExpired:
            print(f"❌ FAIL: {test_name} ({timeout_note(5)})")
            if temp_file:
                Path(temp_file.name).unlink()
            failed += 1
            print("-" * 40)
            continue

        # Read expected output
        expected_path = EXPECTED_DIR / expected_file
        if not expected_path.exists():
            print(f"❌ FAIL: Missing expected output file: {expected_file}")
            if temp_file:
                Path(temp_file.name).unlink()
            failed += 1
            print("-" * 40)
            continue

        expected_output = expected_path.read_text()

        # Check for errors
        errors = []

        # Non-zero exit code is an error
        if result.returncode != 0:
            errors.append(
                f"Expected exit code 0, got {result.returncode}"
            )
            if result.stderr:
                errors.append(f"Stderr: {result.stderr.strip()}")

        # Select the actual output for this test type, then assert that every
        # expected line is present (extra log lines are tolerated).
        actual_output = None
        if test_type == "stdout":
            actual_output = result.stdout
        elif test_type == "stderr":
            actual_output = result.stderr
        elif test_type == "file":
            if not Path(temp_file.name).exists():
                errors.append(f"Log file was not created: {temp_file.name}")
            else:
                actual_output = Path(temp_file.name).read_text()

        if actual_output is not None:
            missing = find_missing_lines(actual_output, expected_output)
            if missing:
                errors.append(
                    f"Missing expected lines in {test_type}:\n"
                    + "\n".join(missing)
                    + f"\n--- Got ---\n{normalize_output(actual_output.strip())}"
                )

        # Report result
        if not errors:
            print(f"✅ PASS: {test_name}")
            passed += 1
        else:
            print(f"❌ FAIL: {test_name}")
            for err in errors:
                print(f"   -> {err}")
            failed += 1

        # Clean up temp file
        if temp_file:
            Path(temp_file.name).unlink()

        print("-" * 40)

    print(f"\n📊 Test Summary: {passed} passed, {failed} failed.")
    return 0 if failed == 0 else 1


def run_emit_check_tests(binary_path):
    """--emit-c --check: the emitted C is COMPILED (syntax-only), so an
    emitter defect that produces uncompilable C fails the command instead
    of exiting 0 — the enabling condition behind four recorded defect
    classes. Three arms: success; a missing include dir FAILS (never
    degrades to a laxer check); a strict flags file (C89) fails through a
    REAL compiler run — pinning the PLUMBING (the compiler runs, its
    nonzero exit propagates, the message reaches the user), not the
    emitter's C standard: the C89 errors come almost entirely from velo's
    own runtime headers, so the arm would still bite if the emitter became
    C89-clean. --check execs ${CC:-cc}, or on an MSVC build $VELO_CC, $CC
    or `cl` (systest/msvc.py finds its environment)."""
    base_env = os.environ
    if common.TARGET_WINDOWS:
        if not msvc.enabled():
            print("⏭️  emit-check tests skipped (needs a POSIX or an MSVC "
                  "build)")
            return 0
        base_env = msvc.environment()
        if base_env is None:
            print("⏭️  emit-check tests skipped (no MSVC compiler: set "
                  "VELO_CC, CC or VELO_VCVARS, or run from a Developer "
                  "prompt)")
            return 0
    root = Path(__file__).resolve().parents[3]
    prog = str(root / "examples" / "ack.velo")
    failures = 0

    def arm(name, env_extra, want_rc, want_err=None):
        nonlocal failures
        env = dict(base_env)
        env.update(env_extra)
        r = run_capped(
            [binary_path, "--quiet", "--emit-c", "--check", prog],
            env=env, **TEXT_UTF8,
        )
        ok = r.returncode == want_rc and (
            want_err is None or want_err in r.stderr
        )
        print(("✅" if ok else "❌") + f" emit_check_{name}")
        if not ok:
            failures += 1
            print(f"   rc={r.returncode} (want {want_rc}); stderr tail: "
                  f"{r.stderr[-200:]}")

    arm("compiles", {}, 0)
    arm("missing_include_fails", {"VELO_CHECK_INCLUDE": "/nonexistent"}, 1,
        "cannot read the include dir")
    arm("missing_compiler_fails",
        {"VELO_CC" if msvc.enabled() else "CC": "velo-no-such-cc"}, 1,
        "not found")
    with tempfile.NamedTemporaryFile("w", suffix=".cflags",
                                     delete=False) as f:
        # cl: a forced include that cannot exist, on every cl version.
        f.write("/FIvelo_no_such_header.h\n" if msvc.enabled()
                else "-std=c89\n-pedantic-errors\n")
        strict = f.name
    try:
        arm("uncompilable_fails", {"VELO_CHECK_CFLAGS_FILE": strict}, 1,
            "does not compile")
    finally:
        os.unlink(strict)
    return 1 if failures else 0


def run_emit_lib_tests(binary_path):
    """--emit-lib writes a FILE (the generated header), and this pins the
    write policy — the one part of EMB1 no in-process test can see, because
    the destructive shape is about a file that already exists on disk.

    A review measured the original: `fopen(hpath, "w")` truncated before the
    backend had decided anything and every codegen-gate refusal then hit
    `remove(hpath)`, so ONE refused compile destroyed a hand-written
    `<stem>.h` sitting where the default path puts it. The fix is
    write-then-rename; the first arm below is that bug, replanted.

    The second arm is the twin the same review found: `--emit-lib-header`
    naming the SOURCE would have overwritten the program with its own
    header, exit 0.

    The third is the include/basename agreement — a header written as
    `renamed.h` while the unit `#include`d `<stem>.h` exited 0 and failed in
    the HOST's build, pointing at generated code."""
    root = Path(__file__).resolve().parents[3]
    failures = 0
    run_dir = common.mkdtemp()
    try:
        src = Path(run_dir) / "libpin.velo"
        # A program with a `main`, so --emit-lib REFUSES it — after the point
        # the destructive version had already truncated the header.
        src.write_text(
            '"""D."""\n\n'
            "@export\n"
            "task add(a: int, b: int) -> int:\n"
            '    """Add."""\n'
            "    return a + b\n\n"
            "task main() -> int:\n"
            '    """m"""\n'
            "    return 0\n"
        )
        hdr = Path(run_dir) / "libpin.h"
        precious = "/* hand-written, must survive a refused compile */\n"
        hdr.write_text(precious)
        r = run_capped([binary_path, "--emit-lib", str(src)],
                           cwd=run_dir, **TEXT_UTF8)
        ok = r.returncode != 0 and hdr.exists() and hdr.read_text() == precious
        print(("✅" if ok else "❌") + " emit_lib_refusal_keeps_existing_header")
        if not ok:
            failures += 1
            print(f"   rc={r.returncode}; header exists={hdr.exists()}")

        # The header path may not name the source: it is WRITTEN.
        r = run_capped(
            [binary_path, "--emit-lib", "--emit-lib-header", str(src),
             str(src)],
            cwd=run_dir, **TEXT_UTF8)
        ok = (r.returncode != 0 and "@export" in src.read_text()
              and "overwrite" in r.stderr)
        print(("✅" if ok else "❌") + " emit_lib_header_may_not_be_the_source")
        if not ok:
            failures += 1
            print(f"   rc={r.returncode}; stderr tail: {r.stderr[-200:]}")

        # A RELOCATED and RENAMED header is included by the name it was
        # actually written under.
        lib = Path(run_dir) / "libok.velo"
        lib.write_text(
            '"""D."""\n\n'
            "@export\n"
            "task add(a: int, b: int) -> int:\n"
            '    """Add."""\n'
            "    return a + b\n"
        )
        other = Path(run_dir) / "sub" / "api.h"
        other.parent.mkdir(exist_ok=True)
        r = run_capped(
            [binary_path, "--emit-lib", "--emit-lib-header", str(other),
             str(lib)],
            cwd=run_dir, **TEXT_UTF8)
        ok = (r.returncode == 0 and other.exists()
              and '#include "api.h"' in r.stdout
              and "libok_add" in other.read_text())
        print(("✅" if ok else "❌") + " emit_lib_header_relocates_and_renames")
        if not ok:
            failures += 1
            print(f"   rc={r.returncode}; header exists={other.exists()}")

        # gitea #1430 DEC-PKG-12: a package module's types mirror under
        # READABLE public names (`<stem>_pkgdemo_geo_Point`), never the
        # reserved run, while the unit's own C names carry the package joint.
        scripts = root / "tests" / "system" / "scripts"
        ph = Path(run_dir) / "pkgdemo_lib.h"
        r = run_capped(
            [binary_path, "--quiet", "--emit-lib", "--emit-lib-header",
             str(ph), str(scripts / "pkgdemo_lib.velo")],
            cwd=run_dir, **TEXT_UTF8)
        htext = ph.read_text() if ph.exists() else ""
        ok = (r.returncode == 0
              and "struct pkgdemo_lib_pkgdemo_geo_Point *pkgdemo_lib_shift("
              in htext
              and "enum pkgdemo_lib_pkgdemo_geo_Color" in htext
              and "___" not in htext
              and "velo_user_pkgdemo___P___geo___M___Point" in r.stdout)
        print(("✅" if ok else "❌") + " emit_lib_package_public_names")
        if not ok:
            failures += 1
            print(f"   rc={r.returncode}; stderr tail: {r.stderr[-200:]}")
        # gitea #1452 DEC-LOG-22: a bare `__name__` in an --emit-lib /
        # --emit-module unit is the unit's own name (its file stem), so two
        # such libraries in one process have distinct logger names; the entry
        # program (--emit-c) still reads "__main__".
        unit = ('"""Unit."""\n\ntask main() -> int:\n'
                '    """Run."""\n    print(__name__)\n    return 0\n')
        lsrc = Path(run_dir) / "namelib.velo"
        lsrc.write_text(
            '"""Unit."""\n\n@export\ntask who() -> str:\n'
            '    """Name."""\n    return __name__\n')
        msrc = Path(run_dir) / "namemod.velo"
        msrc.write_text(unit)
        for flags, src_p, stem in (
                (["--emit-lib", "--emit-lib-header",
                  str(Path(run_dir) / "namelib.h")], lsrc, "namelib"),
                (["--emit-module"], msrc, "namemod"),
                (["--emit-c"], msrc, "__main__")):
            r = run_capped([binary_path, "--quiet", *flags, str(src_p)],
                           cwd=run_dir, **TEXT_UTF8)
            lit = f'velo_cgstr_lit(velo__arena, "{stem}", {len(stem)})'
            ok = (r.returncode == 0 and lit in r.stdout
                  and (stem == "__main__" or "__main__" not in r.stdout))
            print(("✅" if ok else "❌")
                  + f" emit_unit_dunder_name_{flags[0][2:].replace('-', '_')}")
            if not ok:
                failures += 1
                print(f"   rc={r.returncode}; stderr tail: {r.stderr[-200:]}")
        # ...and a flat `pkgdemo_geo.Point` meeting that spelling is refused.
        r = run_capped(
            [binary_path, "--quiet", "--emit-lib", "--emit-lib-header",
             str(Path(run_dir) / "clash.h"),
             str(scripts / "pkgdemo_clash_lib.velo")],
            cwd=run_dir, **TEXT_UTF8)
        ok = (r.returncode != 0
              and "would share the name 'pkgdemo_clash_lib_pkgdemo_geo_Point'"
              in r.stderr)
        print(("✅" if ok else "❌") + " emit_lib_package_public_clash")
        if not ok:
            failures += 1
            print(f"   rc={r.returncode}; stderr tail: {r.stderr[-200:]}")

        # A deferred write error (disk full) must not install a truncated
        # header: the temp name is a symlink to /dev/full, so every buffered
        # write fails at flush/close.
        full = Path("/dev/full")
        if common.TARGET_WINDOWS or not full.exists():
            print("⏭️  emit_lib_header_write_error_installs_nothing "
                  "skipped (needs /dev/full)")
        else:
            fh = Path(run_dir) / "full.h"
            os.symlink("/dev/full", str(fh) + ".velotmp")
            r = run_capped(
                [binary_path, "--emit-lib", "--emit-lib-header", str(fh),
                 str(lib)],
                cwd=run_dir, **TEXT_UTF8)
            ok = (r.returncode != 0 and not fh.exists()
                  and "header" in r.stderr)
            print(("✅" if ok else "❌")
                  + " emit_lib_header_write_error_installs_nothing")
            if not ok:
                failures += 1
                print(f"   rc={r.returncode}; installed={fh.exists()}; "
                      f"stderr tail: {r.stderr[-200:]}")

        # A failed write of the C unit to stdout must not install the header
        # without its unit: stdout is /dev/full, so the flush fails.
        if common.TARGET_WINDOWS or not full.exists():
            print("⏭️  emit_lib_stdout_write_error_installs_nothing "
                  "skipped (needs /dev/full)")
        else:
            fh = Path(run_dir) / "full_out.h"
            r = run_capped(
                ["sh", "-c", 'exec "$@" >/dev/full', "sh", binary_path,
                 "--emit-lib", "--emit-lib-header", str(fh), str(lib)],
                cwd=run_dir, empty_ok=True, **TEXT_UTF8)
            ok = (r.returncode != 0 and not fh.exists()
                  and "stdout" in r.stderr)
            print(("✅" if ok else "❌")
                  + " emit_lib_stdout_write_error_installs_nothing")
            if not ok:
                failures += 1
                print(f"   rc={r.returncode}; installed={fh.exists()}; "
                      f"stderr tail: {r.stderr[-200:]}")

        # --emit-c (plain and --check) and --emit-module write the same unit
        # to stdout: a failed write is an error, not a silent exit 0.
        if full.exists() and not common.TARGET_WINDOWS:
            prog = Path(run_dir) / "outfull.velo"
            prog.write_text(
                '"""Tiny."""\n\ntask main() -> int:\n'
                '    """Run."""\n    return 0\n')
            for flags, label in (
                    (["--emit-c"], "emit_c"),
                    (["--emit-c", "--check"], "emit_c_check"),
                    (["--emit-module"], "emit_module")):
                r = run_capped(
                    ["sh", "-c", 'exec "$@" >/dev/full', "sh", binary_path,
                     *flags, str(prog)],
                    cwd=run_dir, empty_ok=True, **TEXT_UTF8)
                ok = (r.returncode != 0
                      and "error writing the C unit" in r.stderr)
                print(("✅" if ok else "❌")
                      + f" {label}_stdout_write_error_fails")
                if not ok:
                    failures += 1
                    print(f"   rc={r.returncode}; stderr tail: "
                          f"{r.stderr[-200:]}")
        else:
            print("⏭️  emit_c_stdout_write_error_fails skipped "
                  "(needs /dev/full)")

        # THE VM/NATIVE AGREEMENT PIN of the sum fixture (gitea #350 S4):
        # tests/integration/emit_lib/astpass_main.velo calls the SAME
        # exported tasks the C host (test_lang_emit_lib.c) calls through the
        # generated library, one printed line per call, under the VM here.
        # Both sides diff against ONE oracle, astpass.expected, so a tag
        # translation or a None rule that mis-lowered on the C side shows as
        # the host disagreeing with the VM about a line. Run from the
        # fixture's own directory: the twin imports `astpass` by file name.
        twin_dir = root / "tests" / "integration" / "emit_lib"
        r = run_capped([binary_path, "--quiet", "astpass_main.velo"],
                           cwd=twin_dir, timeout=t(60),
                           **TEXT_UTF8)
        want = (twin_dir / "astpass.expected").read_text()
        ok = r.returncode == 0 and r.stdout == want
        print(("✅" if ok else "❌") + " emit_lib_astpass_vm_twin_matches_oracle")
        if not ok:
            failures += 1
            print(f"   rc={r.returncode}; stderr tail: {r.stderr[-300:]}")
            print(f"   --- Got ---\n{r.stdout}   --- Expected ---\n{want}")
    finally:
        shutil.rmtree(run_dir, ignore_errors=True)
    return 1 if failures else 0

SCAFFOLD_TEMPLATES = {
    # template: (args to main.velo, required stdout lines)
    "hello": ([], ["hello, velo"]),
    "cli": (["--name", "ada", "--count", "2"],
            ["hello, ada", "hello, ada"]),
    "pipeline": ([], ["55"]),
    "service": ([], ["HTTP/1.1 200 OK", "hello from demo_service"]),
}


def _scaffold_native_builds(binary_path, run_dir, include, libs, check):
    """Each template's CMakeLists builds the native program with
    velo_add_executable (gitea #1516) against this build tree; the program
    prints what its VM run prints, and `cpack -G TGZ` packages hello's. Two
    more: an application named `run` (a target name the template itself
    defines) builds, and hello configured with -DVELO_ROOT alone takes the
    template's own defaults. `check` counts the failures."""
    env = dict(os.environ)
    cfg = "Debug"
    if common.TARGET_WINDOWS:
        if not msvc.enabled() or msvc.environment() is None:
            print("⏭️  scaffold native builds skipped (needs a POSIX build, "
                  "or an MSVC one with its compiler)")
            return
        # A Developer environment's PATH carries Visual Studio's cmake; the
        # app's CRT must be the runtime libraries' own.
        env = dict(msvc.environment())
        cfg = "Debug" if msvc.CRT == "/MDd" else "Release"
    path = next((v for k, v in env.items() if k.upper() == "PATH"), None)
    cmake = shutil.which("cmake", path=path)
    cpack = shutil.which("cpack", path=path)
    if cmake is None or cpack is None or not include or not libs:
        print("⏭️  scaffold native builds skipped (needs cmake and the "
              "runtime from CMake)")
        return
    root = Path(__file__).resolve().parents[3]
    velo = os.path.abspath(binary_path)
    rt = [x for x in libs.split(";") if x]
    explicit = [f"-DVELO_EXECUTABLE={velo}", f"-DVELO_INCLUDE_DIR={include}",
                "-DVELO_RUNTIME_LIBRARIES=" + ";".join(
                    rt + (["ws2_32"] if common.TARGET_WINDOWS
                          else ["m", "pthread", "dl"]))]

    def build(made, settings):
        """Configure and build @p made; the executable, or None after a
        failed check row."""
        bld = made / "build"
        r = None
        for cmd in ([cmake, "-S", str(made), "-B", str(bld),
                     f"-DCMAKE_BUILD_TYPE={cfg}", f"-DVELO_ROOT={root}",
                     f"-DVELO={velo}", *settings],
                    [cmake, "--build", str(bld), "--config", cfg]):
            r = run_capped(_caged(cmd), env=env, timeout=t(600),
                           **TEXT_UTF8, **_mem_capped())
            if r.returncode != 0:
                return None, r
        name = made.name
        exe = next((p for p in (bld / name, bld / cfg / f"{name}.exe",
                                bld / f"{name}.exe") if p.is_file()), None)
        return exe, r

    def run_app(label, made, settings, margs, want):
        exe, r = build(made, settings)
        if exe is None:
            check(f"{label}_builds_natively", False,
                  "no executable was built" if r.returncode == 0 else
                  f"rc={r.returncode} tail={(r.stdout + r.stderr)[-600:]!r}")
            return None
        check(f"{label}_builds_natively", True)
        r = run_capped(_caged([str(exe), *margs]), cwd=made, env=env,
                       timeout=t(60), **TEXT_UTF8, **_mem_capped())
        check(f"{label}_native_runs",
              r.returncode == 0 and r.stdout.splitlines() == want,
              f"rc={r.returncode} stdout={r.stdout!r} "
              f"stderr={r.stderr[-300:]!r}")
        return exe

    for tmpl, (margs, want) in SCAFFOLD_TEMPLATES.items():
        made = Path(run_dir) / f"demo_{tmpl}"
        exe = run_app(tmpl, made, explicit, margs, want)
        if exe is None or tmpl != "hello":
            continue
        bld = made / "build"
        r = run_capped(_caged([cpack, "-G", "TGZ", "-C", cfg]), cwd=bld,
                       env=env, timeout=t(300), **TEXT_UTF8, **_mem_capped())
        names = []
        for tgz in bld.glob("*.tar.gz"):
            with tarfile.open(tgz) as tf:
                names += tf.getnames()
        check("hello_cpack_packages_the_program",
              r.returncode == 0
              and any(n.endswith(f"/bin/{exe.name}") for n in names),
              f"rc={r.returncode} entries={names[:8]!r} "
              f"tail={(r.stdout + r.stderr)[-300:]!r}")

    # An application named after a target the template defines.
    r = run_capped([velo, "--quiet", "--new", "run"], cwd=run_dir,
                   empty_ok=True, timeout=t(60), **TEXT_UTF8)
    if r.returncode != 0:
        check("named_run_is_written", False, f"rc={r.returncode}")
    else:
        run_app("named_run", Path(run_dir) / "run", explicit, [],
                SCAFFOLD_TEMPLATES["hello"][1])

    # -DVELO_ROOT alone: the template's defaults, when this build tree is
    # <root>/build (not build-asan and the like).
    if (common.TARGET_WINDOWS
            or Path(rt[0]).resolve().parent != root / "build" / "src"):
        print("⏭️  scaffold_hello_velo_root_defaults skipped (the runtime "
              "is not <root>/build)")
        return
    made = Path(run_dir) / "demo_defaults"
    r = run_capped([velo, "--quiet", "--new", str(made)], cwd=run_dir,
                   empty_ok=True, timeout=t(60), **TEXT_UTF8)
    if r.returncode != 0:
        check("velo_root_defaults_is_written", False, f"rc={r.returncode}")
        return
    run_app("velo_root_defaults", made, [], [],
            SCAFFOLD_TEMPLATES["hello"][1])


def run_scaffold_tests(binary_path, include=None, libs=None):
    """`velo --new` (gitea #816): every template is written, has no
    placeholder left, and its main.velo RUNS and prints what the template
    promises; the guide in a new application is the repo's guide byte for
    byte; one template emits C. Refusals: a non-empty directory (exit 2, and
    --force writes into it), an unknown template, a template option without
    --new, and VELO_NEW in the environment never writes anything. Every path
    is relative to a scratch cwd (Windows)."""
    root = Path(__file__).resolve().parents[3]
    guide = (root / "docs" / "velo-for-agents.md").read_bytes()
    failures = 0
    run_dir = common.mkdtemp()

    def check(label, ok, detail=""):
        nonlocal failures
        print(("✅" if ok else "❌") + " scaffold_" + label)
        if not ok:
            failures += 1
            if detail:
                print("   " + detail)

    def velo(args, cwd=run_dir, env=None):
        return run_capped([binary_path, "--quiet", *args], cwd=cwd, env=env,
                          empty_ok=True, timeout=t(60), **TEXT_UTF8)

    try:
        r = velo(["--list-templates"])
        check("list_names_the_templates",
              r.returncode == 0
              and r.stdout.split() == sorted(SCAFFOLD_TEMPLATES),
              f"rc={r.returncode} stdout={r.stdout!r}")
        for tmpl, (margs, want) in SCAFFOLD_TEMPLATES.items():
            app = f"demo_{tmpl}"
            r = velo(["--new", app, "--template", tmpl])
            made = Path(run_dir) / app
            names = ["main.velo", "README.md", "CMakeLists.txt", ".gitignore",
                     "CLAUDE.md", "AGENTS.md"]
            ok = r.returncode == 0 and all((made / n).is_file()
                                           for n in names)
            check(f"{tmpl}_writes_its_files", ok,
                  f"rc={r.returncode} stderr={r.stderr!r}")
            if not ok:
                continue
            leftovers = [n for n in names
                         if b"@NAME@" in (made / n).read_bytes()]
            check(f"{tmpl}_leaves_no_placeholder", not leftovers,
                  f"left in {leftovers}")
            check(f"{tmpl}_guide_is_the_repos_guide",
                  (made / "CLAUDE.md").read_bytes() == guide
                  and (made / "AGENTS.md").read_bytes() == guide)
            r = velo(["--notes-as-errors", "main.velo", *margs], cwd=made)
            got = r.stdout.splitlines()
            check(f"{tmpl}_main_runs", r.returncode == 0 and got == want,
                  f"rc={r.returncode} stdout={r.stdout!r} "
                  f"stderr={r.stderr[-300:]!r}")
        _scaffold_native_builds(binary_path, run_dir, include, libs, check)
        made = Path(run_dir) / "demo_hello"
        r = velo(["--emit-c", "main.velo"], cwd=made)
        check("hello_emits_c", r.returncode == 0 and "main" in r.stdout,
              f"rc={r.returncode} stderr={r.stderr[-200:]!r}")

        r = velo(["--new", "demo_hello"])
        check("nonempty_directory_is_refused",
              r.returncode == 2 and "not empty" in r.stderr,
              f"rc={r.returncode} stderr={r.stderr!r}")
        r = velo(["--new", "demo_hello", "--force", "--template", "cli"])
        check("force_writes_into_it",
              r.returncode == 0
              and b"argparse" in (made / "main.velo").read_bytes(),
              f"rc={r.returncode} stderr={r.stderr!r}")
        r = velo(["--new", "demo_x", "--template", "nope"])
        check("unknown_template_is_refused",
              r.returncode == 2 and "unknown template" in r.stderr
              and not (Path(run_dir) / "demo_x").exists(),
              f"rc={r.returncode} stderr={r.stderr!r}")
        r = velo(["--template", "cli"])
        check("template_without_new_is_refused", r.returncode == 2,
              f"rc={r.returncode} stderr={r.stderr!r}")
        r = velo(["--new", "demo_p", "main.velo"], cwd=made)
        check("new_with_a_program_is_refused",
              r.returncode == 2 and not (made / "demo_p").exists(),
              f"rc={r.returncode} stderr={r.stderr!r}")
        (Path(run_dir) / "afile").write_text("x")
        r = velo(["--new", "afile"])
        check("a_file_is_not_a_directory", r.returncode == 2,
              f"rc={r.returncode} stderr={r.stderr!r}")
        r = velo(["--new", "nested/deeper/app"])
        check("parents_are_created",
              r.returncode == 0
              and (Path(run_dir) / "nested" / "deeper" / "app"
                   / "main.velo").is_file(),
              f"rc={r.returncode} stderr={r.stderr!r}")
        env = dict(os.environ)
        env["VELO_NEW"] = "from_env"
        env["VELO_LIST_TEMPLATES"] = "1"
        env["VELO_FORCE"] = "1"
        env["VELO_TEMPLATE"] = "cli"
        r = velo(["main.velo"], cwd=made, env=env)
        check("env_never_scaffolds",
              r.returncode == 0 and not (Path(run_dir) / "from_env").exists()
              and not (made / "from_env").exists()
              and r.stdout.strip() == "hello, world",
              f"rc={r.returncode} stderr={r.stderr!r}")
    finally:
        shutil.rmtree(run_dir, ignore_errors=True)
    return 1 if failures else 0



def run_decline_report_tests(binary_path):
    """--decline-report (gitea #326): the MACHINE-READABLE twin of
    --why-not-native, pinned independently of the human-readable stderr
    trace `why_not_native_traces_the_rule` (above) already covers.

    Reuses that same fixture (why_not_native.velo) -- five cascading
    CG_DECLINE calls from one root cause, the "read bottom-up" shape that
    row's own comment describes, so this is at least the "two known
    declines" #326 asks the pin to cover, not merely one. Each JSON record
    must parse, carry all seven schema fields, and name a STABLE rule ID
    (`<enclosing C function>:<slug of the reason>`) -- that field is the
    whole point of #326 (a census groups/diffs by it across commits), so its
    exact shape is the contract this pins, not an implementation detail.

    The last check (decline_report_absent_on_parse_error) pins a velo-
    reviewer finding on this same slice: the report is opened only PAST the
    front end, so a program that never gets there leaves no file at all --
    load-bearing for tools/decline_census.sh's declined-vs-compile_error
    classification."""
    root = Path(__file__).resolve().parents[3]
    failures = 0
    run_dir = common.mkdtemp()
    try:
        fixture = root / "tests" / "system" / "scripts" / "why_not_native.velo"
        report = Path(run_dir) / "declines.jsonl"
        r = run_capped(
            [binary_path, "--quiet", "--emit-c",
             f"--decline-report={report}", str(fixture)],
            cwd=run_dir, **TEXT_UTF8)
        records = []
        parse_ok = True
        if report.exists():
            try:
                for line in report.read_text().splitlines():
                    records.append(json.loads(line))
            except json.JSONDecodeError:
                parse_ok = False
        expect_fields = {"file", "decl", "line", "rule", "gate_file",
                         "gate_line", "message"}
        # The FUNCTION half of each rule ID, not the full slug -- the slug
        # half is reason-text prose that may reword; the function that
        # raises a rule is the stable half this pin owns (see the doc
        # comment on cg_rule_id, codegen.c).
        expect_rule_funcs = {
            "domain_await_expr_ok",
            "native_domain_ok",
            "native_block_ok",
            "task_inst_is_native_impl",
            "program_is_native",
        }
        got_rule_funcs = {rec.get("rule", "").split(":", 1)[0]
                          for rec in records}
        ok = (r.returncode == 1 and report.exists() and parse_ok
              and len(records) >= 2
              and all(set(rec.keys()) == expect_fields for rec in records)
              and all(rec["file"] == str(fixture) for rec in records)
              and all(rec["decl"] == "main" for rec in records)
              and all(isinstance(rec["line"], int) and rec["line"] > 0
                      for rec in records)
              and expect_rule_funcs <= got_rule_funcs)
        print(("✅" if ok else "❌") + " decline_report_json_shape")
        if not ok:
            failures += 1
            print(f"   rc={r.returncode}; parse_ok={parse_ok}; "
                 f"records={records}")

        # Independent of --why-not-native: the human trace stays OFF (no
        # "decline:" lines to stderr) while the report still gets every
        # record -- the two switches are never required together.
        ok2 = "decline:" not in r.stderr
        print(("✅" if ok2 else "❌") + " decline_report_independent_of_trace")
        if not ok2:
            failures += 1
            print(f"   stderr: {r.stderr!r}")

        # A fully-native program: the report is still CREATED (an empty file
        # is the honest answer "nothing declined", never "nothing ran" --
        # that ambiguity is exactly what the no-effect-without-emit warning
        # below exists to keep separate), and the exit status is 0.
        native_prog = root / "examples" / "ack.velo"
        report2 = Path(run_dir) / "declines_native.jsonl"
        r2 = run_capped(
            [binary_path, "--quiet", "--emit-c",
             f"--decline-report={report2}", str(native_prog)],
            cwd=run_dir, **TEXT_UTF8)
        ok3 = (r2.returncode == 0 and report2.exists()
              and report2.read_text() == "")
        print(("✅" if ok3 else "❌") + " decline_report_empty_when_native")
        if not ok3:
            failures += 1
            print(f"   rc={r2.returncode}; content={report2.read_text()!r}")

        # No --emit-c/--emit-lib/--emit-module: no effect, and SAYS so --
        # the same posture --why-not-native already has, for the same
        # reason (silence would read as "nothing declined" rather than
        # "nothing ran the gates at all").
        r3 = run_capped(
            [binary_path, f"--decline-report={Path(run_dir) / 'x.jsonl'}",
             str(native_prog)],
            cwd=run_dir, **TEXT_UTF8)
        ok4 = "has no effect without --emit-c" in r3.stderr
        print(("✅" if ok4 else "❌") + " decline_report_warns_without_emit")
        if not ok4:
            failures += 1
            print(f"   stderr: {r3.stderr!r}")

        # --limit and --count shape a scan, --from a --facts; alone they say so.
        for flags, want, row in ((["--limit", "1"], "--limit has no effect without --uses", "query__limit_warns_without_scan"),
                                 (["--count"], "--count has no effect without --uses", "query__count_warns_without_scan"),
                                 (["--from", str(native_prog)], "--from has no effect without --facts", "query_from_warns_without_facts")):
            r_shape = run_capped(
                [binary_path, "--quiet", *flags, str(native_prog)],
                cwd=run_dir, **TEXT_UTF8)
            ok_shape = want in r_shape.stderr
            print(("✅" if ok_shape else "❌") + f" {row}")
            if not ok_shape:
                failures += 1
                print(f"   stderr: {r_shape.stderr!r}")

        # A velo option written after the program file is the program's
        # argument; a mode that never runs the program refuses it (exit 2,
        # nothing written) instead of dropping it.
        late_out = Path(run_dir) / "late_out"
        for mode, row in ((["--emit-exe"], "late_option_refused_emit_exe"),
                          (["--emit-c"], "late_option_refused_emit_c"),
                          (["--dump-tokens"], "late_option_refused_dump_tokens")):
            r_late = run_capped(
                [binary_path, "--quiet", *mode, str(native_prog), "-o",
                 str(late_out)],
                cwd=run_dir, **TEXT_UTF8)
            ok_late = (r_late.returncode == 2 and not late_out.exists()
                       and "before the program file" in r_late.stderr)
            print(("✅" if ok_late else "❌") + f" {row}")
            if not ok_late:
                failures += 1
                print(f"   rc={r_late.returncode} stderr: {r_late.stderr!r}")

        # The refusal reads every trailing argument, not only the first.
        r_late2 = run_capped(
            [binary_path, "--quiet", "--emit-exe", str(native_prog), "extra",
             "-o", str(late_out)],
            cwd=run_dir, **TEXT_UTF8)
        ok_late2 = r_late2.returncode == 2 and not late_out.exists()
        print(("✅" if ok_late2 else "❌") + " late_option_refused_after_positional")
        if not ok_late2:
            failures += 1
            print(f"   rc={r_late2.returncode} stderr: {r_late2.stderr!r}")
        # --check alone runs the program: its trailing arguments stay its own.
        r_late3 = run_capped(
            [binary_path, "--quiet", "--check", str(native_prog), "-x"],
            cwd=run_dir, **TEXT_UTF8)
        ok_late3 = "nothing runs the program" not in r_late3.stderr
        print(("✅" if ok_late3 else "❌") + " late_option_kept_for_a_run_mode")
        if not ok_late3:
            failures += 1
            print(f"   rc={r_late3.returncode} stderr: {r_late3.stderr!r}")

        # A program that never gets PAST the front end (a syntax error, here
        # -- lex/parse/typecheck) must leave NO report file at all, not an
        # empty one -- codegen.h's own doc calls this out, and
        # tools/decline_census.sh's `run_one` relies on exactly this
        # distinction to tell a genuine codegen DECLINE (report file
        # present) apart from a program that never reached codegen's gates
        # at all (no file). Reviewed finding (gitea #326 velo-reviewer
        # pass): this was real and reproducible but had no direct pin.
        bad_prog = Path(run_dir) / "syntax_error.velo"
        bad_prog.write_text('"""d."""\ntask main() -> int:\n    return (\n')
        report3 = Path(run_dir) / "declines_syntax_error.jsonl"
        r4 = run_capped(
            [binary_path, "--quiet", "--emit-c",
             f"--decline-report={report3}", str(bad_prog)],
            cwd=run_dir, **TEXT_UTF8)
        ok5 = r4.returncode == 1 and not report3.exists()
        print(("✅" if ok5 else "❌") + " decline_report_absent_on_parse_error")
        if not ok5:
            failures += 1
            print(f"   rc={r4.returncode}; report exists={report3.exists()}")
    finally:
        shutil.rmtree(run_dir, ignore_errors=True)
    return 1 if failures else 0
