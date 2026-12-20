# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""The shell's line language, scripts and signals: `--shell-cmd`, `vsh.velo -c`
and `-f`, `.velosh` files and the `--shell` REPL."""

import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

from . import common
from .common import (SCRIPT_DIR, TEXT_UTF8, die_with_harness, run_capped, t,
                     timeout_note)
from .shell_grep_sed_rows import GREP_SED_CASES


# The pipeline language. Each row runs on `--shell-cmd` (native) and through
# `vsh.velo -c` on the VM, which must agree byte for byte.
# (name, line, expected stdout or None, status, {file: expected text})
PIPE_FIX = {
    "a b": "blank\nline\n",
    "it's": "quote\n",
    "say x": "both\n",
    "in.txt": "a\nb\nc\n"}
PIPE_BOTH = 'sh -c "echo o; echo e 1>&2"'
PROC_BAD = "proc: 99999: no such scheduler\n"
PIPE_TEST_CASES = [
    # Every mix of the three kinds of stage.
    ("builtin_to_module", "help | head -n 1", "Commands:\n", 0, {}),
    ("builtin_to_external", "help | sed -n 1p", "Commands:\n", 0, {}),
    ("module_to_module", "cat in.txt | head -n 2", "a\nb\n", 0, {}),
    ("module_to_external", "cat in.txt | tr a-c A-C", "A\nB\nC\n", 0, {}),
    ("module_to_builtin", "cat in.txt | help version", None, 0, {}),
    ("external_to_module", "printf 'x\\ny\\n' | wc -l", "2\n", 0, {}),
    ("external_to_external", "printf 'hi' | tr h H", "Hi", 0, {}),
    ("three_mixed", "cat in.txt | tr a-c A-C | head -n 1", "A\n", 0, {}),
    ("long_chain_eof", "echo a | cat | cat | cat | cat | wc -l", "1\n", 0, {}),
    # Redirects, and their order.
    ("trunc", "echo x > f", "", 0, {"f": "x\n"}),
    ("append", "cat in.txt >> g", "", 0,
     {"g": "before\na\nb\nc\n"}),
    ("stderr_file", PIPE_BOTH + " 2> f", "o\n", 0, {"f": "e\n"}),
    ("stderr_append", PIPE_BOTH + " 2>> g", "o\n", 0, {"g": "before\ne\n"}),
    ("both_to_file", PIPE_BOTH + " > f 2>&1", "", 0, {"f": "o\ne\n"}),
    ("order_matters", PIPE_BOTH + " 2>&1 > f", "e\n", 0, {"f": "o\n"}),
    ("stdout_to_stderr", "echo x 1>&2 2> f", "", 0, {"f": ""}),
    ("stdin_file", "cat < in.txt", "a\nb\nc\n", 0, {}),
    ("stdin_external", "tr a-c A-C < in.txt", "A\nB\nC\n", 0, {}),
    ("redirect_in_a_pipe", "cat < in.txt | wc -l > f", "", 0, {"f": "3\n"}),
    ("stderr_into_a_pipe", PIPE_BOTH + " 2>&1 | wc -l", "2\n", 0, {}),
    ("builtin_to_file", "help > f", "", 0, None),
    ("redirect_alone", "> f", "", 0, {"f": ""}),
    # Status: the last stage's, as a shell has it.
    ("missing_is_127", "nosuchcommand", "", 127, {}),
    ("missing_last_is_127", "echo x | nosuchcommand", "", 127, {}),
    ("missing_first_is_last_status", "nosuchcommand | cat", "", 0, {}),
    ("last_status_wins", "sh -c 'exit 3' | sh -c 'exit 4'", "", 4, {}),
    ("signal_is_128_plus", "sh -c 'kill -KILL $$'", "", 137, {}),
    # A C row's status: `dbg run` that starts no debuggee is 1; `proc` and
    # `eval` say 1 for a bad operand or a failed line and 2 for usage.
    ("dbg_unreadable_is_1", "dbg run nosuchprog.velo > /dev/null", "", 1, {}),
    ("dbg_run_usage_is_1", "dbg run > /dev/null", "", 1, {}),
    ("dbg_unreadable_in_a_pipe", "dbg run nosuchprog.velo | cat; echo $?",
     "velo: nosuchprog.velo: error: cannot read module\n0\n", 0, {}),
    ("c_row_status_zero", "stats > /dev/null", "", 0, {}),
    ("proc_ok_is_0", "proc 0 > /dev/null", "", 0, {}),
    ("proc_no_such_is_1", "proc 99999 > /dev/null", "", 1, {}),
    ("proc_usage_is_2", "proc > /dev/null", "", 2, {}),
    ("eval_error_is_1", "eval '(car 1)' > /dev/null", "", 1, {}),
    ("eval_read_error_is_1", "eval '(' > /dev/null", "", 1, {}),
    ("eval_usage_is_2", "eval > /dev/null", "", 2, {}),
    ("eval_ok_is_0", "eval '(+ 1 2)' > /dev/null", "", 0, {}),
    # `kill` is the shell's own and POSIX's: a job, by `$!` or `%n`.
    ("kill_a_job", "sleep 30.31 & kill $!; wait $!; echo $?", "143\n", 0, {}),
    ("kill_a_job_by_spec", "sleep 30.32 & kill -s KILL %1; wait $!; echo $?",
     "137\n", 0, {}),
    ("kill_a_running_job", "sleep 30.37 & sleep 0.3; kill $!; wait $!; echo $?",
     "143\n", 0, {}),
    ("kill_a_stage_job", "cat /dev/zero > /dev/null & kill $!; wait $!; "
     "echo $?", "143\n", 0, {}),
    ("kill_a_pipeline_job", "cat /dev/zero | cat > /dev/null & kill $!; "
     "wait $!; echo $?", "143\n", 0, {}),
    ("kill_a_function_job", "f() { sleep 30.33; }; f & kill $!; wait $!; "
     "echo $?", "143\n", 0, {}),
    ("kill_leaves_the_others", "sleep 0.2 & a=$!; sleep 30.34 & kill $!; "
     "wait $a; echo $?; wait $!; echo $?", "0\n143\n", 0, {}),
    ("kill_an_ended_job_is_no_error", "true & wait $!; kill $!; echo $?",
     "0\n", 0, {}),
    # A command with newlines in it is read as a script is.
    ("newline_compound", "f() { echo hi; }\nf", "hi\n", 0, {}),
    ("newline_if", "if true; then\n    echo y\nfi\necho z", "y\nz\n", 0, {}),
    ("newline_exit", "echo a\nexit 3\necho b", "a\n", 3, {}),
    ("newline_syntax_error_runs_what_came_before", "echo a\nif", "a\n", 2,
     {}),
    ("newline_in_quotes", 'echo "a\nb"', "a\nb\n", 0, {}),
    ("wait_by_spec", "sh -c 'exit 3' & wait %1; echo $?", "3\n", 0, {}),
    ("wait_by_last_spec", "sh -c 'exit 4' & wait %%; echo $?", "4\n", 0, {}),
    ("wait_no_such_spec", "wait %9; echo $?", "127\n", 0, {}),
    ("backslash_newline_in_quotes_joins", 'echo "a\\\nb"', "ab\n", 0, {}),
    ("newline_trailing", "echo a\n", "a\n", 0, {}),
    ("kill_hup_then_wait_in_a_function", "f() { wait $1; }; sleep 30.38 & "
     "kill -s HUP $!; f $!; echo after=$?", "after=129\n", 0, {}),
    ("kill_hup_then_wait_in_a_subshell", "sleep 30.39 & kill -s HUP $!; "
     "(wait $!); echo after=$?", "after=129\n", 0, {}),
    ("kill_no_operand", "kill", "", 2, {}),
    ("kill_no_such_job", "kill %9; echo $?", "1\n", 0, {}),
    ("kill_not_a_job", "kill abc", "", 2, {}),
    ("kill_bad_signal", "kill -s NOPE 1", "", 2, {}),
    ("kill_signal_needs_a_value", "kill -s", "", 2, {}),
    ("kill_list_a_status", "kill -l 143; kill -l 2; kill -l 137", "TERM\nINT\n"
     "KILL\n", 0, {}),
    ("kill_list", "kill -l | head -n 3", "HUP\nINT\nQUIT\n", 0, {}),
    ("kill_list_bad", "kill -l 0", "", 2, {}),
    ("wc_chars_bytes", "printf 'h\\303\\251llo' | wc -m", "5\n", 0, {}),
    ("wc_c_is_bytes", "printf 'h\\303\\251llo' | wc -c", "6\n", 0, {}),
    ("wc_grouped", "printf 'a b\\n' | wc -lwc", "      1       2       4\n", 0, {}),
    # coreutils' spacing: a lone count unpadded, columns as wide as the total's
    # digits for files and 7 for stdin, and a `total` line for several inputs.
    ("wc_one_file_no_pad", "wc -l in.txt", "3 in.txt\n", 0, {}),
    ("wc_two_files_total", "wc in.txt in.txt", " 3  3  6 in.txt\n 3  3  6 in.txt\n"
     " 6  6 12 total\n", 0, {}),
    ("wc_two_files_one_count", "wc -l in.txt in.txt", " 3 in.txt\n 3 in.txt\n"
     " 6 total\n", 0, {}),
    ("wc_stdin_and_file", "printf 'x\\n' | wc -l in.txt -", "      3 in.txt\n"
     "      1 -\n      4 total\n", 0, {}),
    # gitea #954: a quote, a `$(` and a backslash-newline span lines.
    ("quote_spans_lines", 'echo "a\nb" | wc -l', "2\n", 0, {}),
    ("single_quote_spans_lines", "echo 'x\n#y'", "x\n#y\n", 0, {}),
    ("subst_spans_lines", 'x=$(echo p;\necho q)\necho "$x"', "p\nq\n", 0, {}),
    ("backslash_newline_joins", "echo one \\\ntwo", "one two\n", 0, {}),
    ("comment_quote_is_no_quote", "echo hi # it's\necho ok", "hi\nok\n", 0,
     {}),
    ("comment_after_an_operator", "echo hi;# it's\necho ok", "hi\nok\n", 0,
     {}),
    ("comment_line_inside_a_subst", "x=$(echo a\n# it's a comment\necho b)\n"
     'echo "$x"', "a\nb\n", 0, {}),
    ("nested_quotes_in_subst", 'echo "$(echo ")")"', ")\n", 0, {}),
    # gitea #983: outside a REPL a status of 130 is an ordinary one, as in sh
    # (a REPL ends its line on it: _session_130_row, gitea #943).
    ("status_130_in_a_pipeline_is_the_last_stages", "sh -c 'exit 130' | cat | "
     "wc -l", "0\n", 0, {}),
    ("status_130_does_not_stop_the_list",
     "sh -c 'exit 130' | cat | wc -l; echo goes", "0\ngoes\n", 0, {}),
    # gitea #952: a bare number that is no live job is a pid, signalled as
    # kill(2) does (`/proc/self/stat` gives the sh its own pid; `$$` in '...'
    # is not read as sh reads it).
    ("kill_a_pid", "[ -r /proc/self/stat ] || exit 1; rm -f pidk1; sh -c 'read p x < /proc/self/stat; echo $p > pidk1; exec "
     "sleep 30.51' & while [ ! -s pidk1 ]; do sleep 0.1; done; kill -s TERM "
     "$(cat pidk1); wait $!; echo $?", "143\n", 0, None),
    ("kill_a_pid_probe_and_kill", "[ -r /proc/self/stat ] || exit 1; rm -f pidk2; sh -c 'read p x < /proc/self/stat; echo $p "
     "> pidk2; exec sleep 30.52' & while [ ! -s pidk2 ]; do sleep 0.1; done; kill "
     "-0 $(cat pidk2); echo probe=$?; kill -KILL $(cat pidk2); wait $!; echo $?",
     "probe=0\n137\n", 0, None),
    ("kill_no_such_pid", "kill -0 99999999; echo $?", "1\n", 0, None),
    ("kill_a_forgotten_job_id_is_no_pid", "sleep 0.1 & wait; kill $!; echo $?",
     "1\n", 0, None),
    ("subst_unclosed_if", 'x=$(if true; then echo a); echo "[$x]"', "[]\n", 0, {}),
    ("subst_unclosed_for", 'x=$(for i in 1; do echo a); echo "[$x]"', "[]\n", 0,
     {}),
    ("subst_unclosed_while", 'x=$(while false; do echo a); echo "[$x]"', "[]\n", 0,
     {}),
    ("comment_mid_line_inside_a_subst", "x=$(echo a # )\necho b)\n"
     'echo "$x"', "a\nb\n", 0, {}),
    ("kill_a_pid_too_big", "kill -0 4294967295; echo $?; kill -0 4294967296; "
     "echo $?", "1\n1\n", 0, None),
    ("kill_a_pid_not_permitted", "kill -0 1; echo $?",
     "0\n" if getattr(os, "geteuid", lambda: 1)() == 0 else "1\n", 0, None),
    *GREP_SED_CASES,
    ("kill_is_not_a_program", "command kill -l 9", "KILL\n", 0, {}),
    ("kill_in_a_pipe", "sleep 30.35 & kill $! | cat; wait $!; echo $?",
     "143\n", 0, {}),
    ("failed_redirect_fails_its_stage", "cat < nosuchfile", "", 1, {}),
    ("other_stages_run", "cat < nosuchfile | wc -l", "0\n", 0, {}),
    ("reader_gone_ends_a_module", "cat in.txt | sh -c 'exit 5'", "", 5, {}),
    ("a_blank_word_reaches_a_module", 'cat "a b"', "blank\nline\n", 0, {}),
    ("a_quote_reaches_a_module", """cat "it's" 'say x'""", "quote\nboth\n", 0,
     {}),
    ("a_blank_word_in_head", """head -n 1 'a b'""", "blank\n", 0, {}),
    ("an_empty_word_reaches_a_module", 'cat ""', "cat: : unable to open file\n",
     1, {}),
    # The C rows that run on the line's task.
    ("c_row_to_module", "proc 99999 | cat", PROC_BAD, 0, {}),
    ("module_to_c_row", "cat in.txt | eval 1", "1\n", 0, {}),
    ("c_row_to_file", "proc 99999 > f", "", 1, {"f": PROC_BAD}),
    ("c_row_to_program", "proc 99999 | tr a-z A-Z",
     "PROC: 99999: NO SUCH SCHEDULER\n", 0, {}),
    # An edge between two programs is a blocking pipe: a program sees no
    # EAGAIN from the shell's description, however it waits.
    ("program_reads_a_slow_program", "sh -c 'sleep 0.2; echo a' | tr a-z A-Z",
     "A\n", 0, {}),
    ("program_outruns_a_slow_program",
     "sh -c 'yes | head -c 300000' | sh -c 'sleep 0.3; wc -c' | tr -d ' '",
     "300000\n", 0, {}),
    ("programs_around_a_module", "sh -c 'sleep 0.2; echo a' | cat | "
     "tr a-z A-Z", "A\n", 0, {}),
    ("builtin_reader_gone", "help | sh -c 'exit 5'", "", 5, {}),
    ("c_row_reader_gone", "proc 0 | sh -c 'exit 5'", "", 5, {}),
    ("eval_keeps_no_pipe", "eval '(+ 1 2)' | cat", "3\n", 0, {}),
    ("eval_alias_lisp", "lisp '(* 6 7)'", "42\n", 0, {}),
    ("evals_together", "eval 1 | eval 2 | eval 3 | cat", "3\n", 0, {}),
    ("c_rows_together", "help | stats | top | proc 0 | proc 99999 | cat",
     PROC_BAD, 0, {}),
    ("c_rows_in_a_list", "proc 99999; proc 99998 || eval 2",
     PROC_BAD + "proc: 99998: no such scheduler\n2\n", 0, {}),
    ("no_slot_keeps_the_file", "echo x 3> g", "", 1, {"g": "before\n"}),
    ("dup_then_redirect_glued", PIPE_BOTH + " 2>&1>f", "e\n", 0, {"f": "o\n"}),
    ("syntax", "| cat", "", 2, {}),
    ("syntax_trailing_pipe", "cat |", "", 2, {}),
    ("syntax_quote", "echo 'x", "", 2, {}),
    ("syntax_redirect", "echo >", "", 2, {}),
    # Words.
    ("quoted_operator", "echo 'a|b' \"c>d\"", "a|b c>d\n", 0, {}),
    ("quoted_word_external", "printf '%s' 'a  b'", "a  b", 0, {}),
    ("comment", "echo x # | y", "x\n", 0, {}),
    ("digit_word_not_a_stream", "echo a2 > f", "", 0, {"f": "a2\n"}),
    # Lists: `&&` and `||` have one level, read left to right.
    ("semi", "echo a; echo b", "a\nb\n", 0, {}),
    ("semi_glued", "echo a;echo b", "a\nb\n", 0, {}),
    ("semi_trailing", "echo a;", "a\n", 0, {}),
    ("semi_status_is_the_last", "false; true", "", 0, {}),
    ("and_on_zero", "true && echo y", "y\n", 0, {}),
    ("and_on_nonzero", "false && echo y", "", 1, {}),
    ("or_on_nonzero", "false || echo y", "y\n", 0, {}),
    ("or_on_zero", "true || echo y", "", 0, {}),
    ("and_or", "false && echo a || echo b", "b\n", 0, {}),
    ("or_and", "true || echo a && echo b", "b\n", 0, {}),
    ("list_of_pipelines", "echo a | cat && echo b | cat", "a\nb\n", 0, {}),
    ("list_with_redirects", "echo a > f; echo b >> f", "", 0, {"f": "a\nb\n"}),
    ("quoted_list_operators", "echo 'a;b' \"c&&d\"", "a;b c&&d\n", 0, {}),
    # `$?`: outside '...', read when its pipeline starts.
    ("status_word", "sh -c 'exit 3'; echo $?", "3\n", 0, {}),
    ("status_quoted", "false; echo \"s=$?\" '$?'", "s=1 $?\n", 0, {}),
    ("status_escaped", "false; echo \\$? \"\\$?\"", "$? $?\n", 0, {}),
    ("status_in_a_path", "false; echo x > g$?", "", 0, {"g1": "x\n"}),
    ("status_to_a_stage", "false; echo $? | cat", "1\n", 0, {}),
    ("status_to_a_program", "false; printf %s $?", "1", 0, {}),
    ("status_twice_in_a_word", "false; echo $?$?", "11\n", 0, {}),
    ("status_of_a_skip", "false && true; echo $?", "1\n", 0, {}),
    ("status_starts_zero", "echo $?", "0\n", 0, {}),
    ("a_lone_dollar", "echo a$ b", "a$ b\n", 0, {}),
    # What is not the language is refused, never run as text.
    ("positional_unset", "echo \"[$1]\" $#", "[] 0\n", 0, {}),
    ("default_word", 'echo "${x:-y}"', "y\n", 0, {}),
    ("refused_special", "echo $$", "", 2, {}),
    ("substitution", "echo $(echo hi) \"$(printf 'a\\n\\n')\"", "hi a\n", 0,
     {}),
    ("refused_backquote", "echo `date`", "", 2, {}),
    ("background_waited", "echo a & wait", "a\n", 0, {}),
    ("single_quotes_hide_all", "echo '$HOME `x` &'", "$HOME `x` &\n", 0, {}),
    ("syntax_dangling_and", "echo a &&", "", 2, {}),
    ("syntax_dangling_or", "echo a ||", "", 2, {}),
    ("syntax_leading_semi", "; echo a", "", 2, {}),
    ("syntax_double_semi", "echo a;; echo b", "", 2, {}),
    ("syntax_runs_nothing", "echo a; |", "", 2, {}),
    ("a_status_of_130_goes_on", "sh -c 'exit 130'; echo on", "on\n", 0, {}),
    # `exit`: alone it ends the line, in a pipeline it is a subshell's.
    ("exit_status", "exit 7", "", 7, {}),
    ("exit_alias", "quit 7", "", 7, {}),
    ("exit_ends_the_line", "exit 3; echo no", "", 3, {}),
    ("exit_as_a_byte", "exit 300", "", 44, {}),
    ("exit_keeps_the_status", "sh -c 'exit 5'; exit", "", 5, {}),
    ("exit_of_the_status", "sh -c 'exit 5'; exit $?", "", 5, {}),
    ("exit_bad_word", "exit x; echo no", "", 2, {}),
    ("exit_after_and", "true && exit 4; echo no", "", 4, {}),
    ("exit_skipped", "false && exit 4; echo on", "on\n", 0, {}),
    ("exit_with_a_redirect", "exit 4 > f", "", 4, {"f": ""}),
    ("exit_first_stage", "exit 7 | cat; echo on", "on\n", 0, {}),
    ("exit_last_stage", "echo x | exit 7; echo $?", "7\n", 0, {}),
    # pipefail.
    ("no_pipefail", "false | true", "", 0, {}),
    ("pipefail", "set -o pipefail; false | true", "", 1, {}),
    ("pipefail_rightmost", "set -o pipefail; sh -c 'exit 3' | sh -c 'exit 4' "
     "| true", "", 4, {}),
    ("pipefail_all_zero", "set -o pipefail; true | true", "", 0, {}),
    ("pipefail_off", "set -o pipefail; set +o pipefail; false | true", "", 0,
     {}),
    ("pipefail_one_stage", "set -o pipefail; sh -c 'exit 3'", "", 3, {}),
    ("pipefail_a_redirect", "set -o pipefail; cat < nosuchfile | true", "", 1,
     {}),
    ("pipefail_reader_gone", "set -o pipefail; yes | head -n 1 > f", "", 141,
     {"f": "y\n"}),
    ("pipefail_in_a_stage", "set -o pipefail | cat; false | true", "", 0, {}),
    ("pipefail_stderr_gone", "set -o pipefail; nosuchcommand 2>&1 | true; "
     "echo on", "on\n", 0, {}),
    ("set_refused", "set -e", "", 2, {}),
    ("stage_bound", " | ".join(["cat"] * 129), "", 126, {}),
    # Variables.
    ("var_assign", "x=1; echo $x", "1\n", 0, {}),
    ("var_braces", "x=1; echo ${x}a", "1a\n", 0, {}),
    ("var_unset_is_empty", 'echo "[$nosuchvar]"', "[]\n", 0, {}),
    ("var_unquoted_empty_is_no_word", "x=; printf '[%s]' $x y", "[y]", 0, {}),
    ("var_quoted_empty_is_a_word", "x=; printf '[%s]' \"$x\" y", "[][y]", 0,
     {}),
    ("var_splits", "x='a  b'; printf '[%s]' $x", "[a][b]", 0, {}),
    ("var_stays_whole", "x='a  b'; printf '[%s]' \"$x\"", "[a  b]", 0, {}),
    ("var_in_single_quotes", "x=1; echo '$x'", "$x\n", 0, {}),
    ("var_in_a_redirect_never_splits", "x='g 2'; echo y > \"$x\"; cat 'g 2'",
     "y\n", 0, {"g 2": "y\n"}),
    ("var_from_the_environment", 'echo "$VSH_TEST_VAR"', "seen\n", 0, {}),
    ("var_quoted_is_no_assignment", '"x=1"', "", 127, {}),
    ("var_a_later_word_is_no_assignment", "echo x=1", "x=1\n", 0, {}),
    ("var_left_to_right", "a=1 b=$a; echo $b", "1\n", 0, {}),
    ("var_status_is_zero", "false; x=1; echo $?", "0\n", 0, {}),
    ("var_in_a_pipeline_is_a_subshells", "x=1 | cat; echo \"[$x]\"", "[]\n", 0,
     {}),
    ("var_before_a_command", "x=1 sh -c 'echo $x'; echo \"[$x]\"", "1\n[]\n",
     0, {}),
    ("var_with_a_redirect", "x=1 > f; echo $x", "1\n", 0, {"f": ""}),
    ("var_ifs", "IFS=:; x=a:b; printf '[%s]' $x", "[a][b]", 0, {}),
    ("var_exported_reaches_a_program", "VSH_TEST_VAR=x; sh -c 'echo "
     "$VSH_TEST_VAR'", "x\n", 0, {}),
    ("var_a_value_has_a_bound", "x=aaaaaaaaaaaaaaaa; while :; do x=$x$x; done",
     "", 2, {}),
    ("for_a_word_has_the_bound", "x=aaaaaaaaaaaaaaaa; i=0; while [ $i -lt 11 ];"
     " do x=$x$x; i=$((i + 1)); done; for y in \"$x$x$x\"; do echo n; done; "
     "echo n", "", 2, {}),
    # Arithmetic.
    ("arith", "echo $((1 + 2 * 3)) $(( (1 + 2) * 3 ))", "7 9\n", 0, {}),
    ("arith_truncates", "echo $((-7 / 2)) $((-7 % 3))", "-3 -1\n", 0, {}),
    ("arith_names", "x=4; echo $((x + $x)) $((nosuchvar + 1))", "8 1\n", 0, {}),
    ("arith_compares", "echo $((1 < 2)) $((2 == 3))", "1 0\n", 0, {}),
    ("arith_operators_in_a_word", "echo $((1<2))", "1\n", 0, {}),
    ("arith_by_zero_ends_the_line", "echo $((1 / 0)); echo x", None, 2, {}),
    ("arith_bad_name", "x=a; echo $((x + 1))", "", 2, {}),
    ("arith_unclosed", "echo $((1", "", 2, {}),
    ("arith_refused_operator", "echo $((1 ^ 2))", "", 2, {}),
    # The devices, and bytes that are no lines.
    ("dev_null_is_empty", "cat /dev/null", "", 0, {}),
    ("dev_null_takes_a_write", "echo x > /dev/null", "", 0, {}),
    ("dev_zero_takes_a_write", "echo x > /dev/zero", "", 0, {}),
    ("dev_zero_reads", "cat /dev/zero | head -c 8 | wc -b", "8\n", 0, {}),
    ("dev_urandom_reads", "cat /dev/urandom | head -c 16 | wc -b", "16\n", 0,
     {}),
    ("dev_random_reads", "cat /dev/random | head -c 16 | wc -b", "16\n", 0, {}),
    ("dev_zero_is_zeros", "head -c 4 /dev/zero | od -An -tx1 | tr -d ' \\n'"
     "; echo",
     "00000000\n", 0, {}),
    ("cat_adds_no_newline", "printf x > f; cat f | wc -b", "1\n", 0, None),
    ("cat_keeps_a_nul", "printf 'a\\000b' | cat | wc -b", "3\n", 0, {}),
    ("cat_flags_still_lines", "cat -n in.txt | wc -l", "3\n", 0, {}),
    ("head_bytes", "head -c 3 in.txt | wc -b", "3\n", 0, {}),
    ("head_bytes_past_the_end", "head -c 99 in.txt | wc -b", "6\n", 0, {}),
    ("head_bytes_zero", "head -c 0 in.txt", "", 0, {}),
    ("head_lines_zero", "head -n 0 in.txt", "", 0, {}),
    # Compounds, on one line.
    ("if_one_line", "if true; then echo y; else echo n; fi", "y\n", 0, {}),
    ("if_then_status", "if true; then false; fi", "", 1, {}),
    ("if_no_branch_is_zero", "if false; then echo n; fi", "", 0, {}),
    ("elif", "if false; then :; elif true; then echo y; fi", "y\n", 0, {}),
    ("while_counts", "i=0; while [ $i -lt 2 ]; do i=$((i + 1)); done; echo $i",
     "2\n", 0, {}),
    ("until_counts", "i=0; until [ $i = 2 ]; do i=$((i + 1)); done; echo $i",
     "2\n", 0, {}),
    ("for_words", "for x in a 'b c'; do echo $x; done", "a\nb c\n", 0, {}),
    ("for_splits", "l='1 2'; for x in $l; do echo $x; done", "1\n2\n", 0, {}),
    ("for_none", "for x in; do echo n; done", "", 0, {}),
    ("for_a_stage_sees_it", "for x in a; do echo $x | cat; done", "a\n", 0, {}),
    ("break_out", "for x in 1 2; do echo $x; break; done", "1\n", 0, {}),
    ("break_two", "for a in 1 2; do for b in 3 4; do echo $b; break 2; done; "
     "done", "3\n", 0, {}),
    ("continue_on", "for x in 1 2; do continue; echo n; done; echo y", "y\n",
     0, {}),
    ("continue_two", "for a in 1 2; do for b in 3; do continue 2; done; echo n;"
     " done", "", 0, {}),
    ("break_in_an_if", "while :; do if true; then break; fi; done; echo y",
     "y\n", 0, {}),
    ("break_in_a_pipeline_is_a_subshells", "for x in 1 2; do break | cat; "
     "echo $x; done", "1\n2\n", 0, {}),
    ("exit_in_a_loop", "while :; do exit 5; done; echo n", "", 5, {}),
    ("a_status_of_130_goes_on_in_a_loop", "for x in 1 2; do sh -c 'exit 130'; "
     "echo n; done", "n\nn\n", 0, {}),
    ("not", "! false; echo $?; ! true; echo $?", "0\n1\n", 0, {}),
    ("not_in_a_condition", "if ! false; then echo y; fi", "y\n", 0, {}),
    ("compound_after_and", "false && if true; then echo n; fi; echo $?",
     "1\n", 0, {}),
    ("colon", "false; :; echo $?", "0\n", 0, {}),
    ("reserved_as_a_word", "echo if then done", "if then done\n", 0, {}),
    ("reserved_quoted_is_a_command", "'if'", "", 127, {}),
    ("syntax_no_fi", "if true; then echo n", "", 2, {}),
    ("syntax_no_done", "while true; do echo n", "", 2, {}),
    ("syntax_stray_fi", "fi", "", 2, {}),
    ("syntax_stray_done", "done", "", 2, {}),
    ("syntax_stray_then", "then", "", 2, {}),
    ("syntax_empty_then", "if true; then fi", "", 2, {}),
    ("syntax_empty_condition", "if then echo n; fi", "", 2, {}),
    ("syntax_empty_do", "while true; do done", "", 2, {}),
    ("syntax_else_twice", "if true; then :; else :; else :; fi", "", 2, {}),
    ("syntax_break_outside", "break", "", 2, {}),
    ("syntax_break_word", "for x in 1; do break $x; done", "", 2, {}),
    ("syntax_break_in_the_condition", "while break; do :; done", "", 2, {}),
    ("syntax_for_no_in", "for x; do echo n; done", "", 2, {}),
    ("syntax_for_bad_name", "for 1x in a; do echo n; done", "", 2, {}),
    ("syntax_compound_runs_nothing", "echo n; if true; then echo n", "", 2, {}),
    ("syntax_command_in_a_for_head", "for x in a; echo n; do echo $x; done", "",
     2, {}),
    ("syntax_for_in_a_for_head", "for x in a; for y in b; do :; done; do :; "
     "done", "", 2, {}),
    ("syntax_for_after_fi", "if true; then :; fi for x in a; do :; done", "", 2,
     {}),
    ("syntax_then_after_and", "if true && then echo n; fi", "", 2, {}),
    ("syntax_not_twice", "! ! true", "", 2, {}),
    # sh's built-ins are the shell's on every platform: no PATH reaches them.
    ("builtins_without_path", "PATH=/nonexistent; [ a = a ] && test 1 -lt 2 "
     "&& true && ! false && echo y && printf '%s\\n' z", "y\nz\n", 0, {}),
    ("command_reaches_the_program", "PATH=/nonexistent; command [ a = a ]",
     "", 127, {}),
    ("a_path_reaches_the_program", "/bin/sh -c 'exit 1'", "", 1, {}),
    ("echo_n_and_escapes", "echo -n x; echo 'y\\tz' 'c\\cgone'", "xy\tz c",
     0, {}),
    ("test_malformed", "[ 1 -eq x ]", "", 2, {}),
    ("read_splits", "echo 'a b  c d' > f; read -r x y < f; echo \"[$x][$y]\"",
     "[a][b  c d]\n", 0, None),
    ("read_at_eof", "read -r x < /dev/null; echo $?", "1\n", 0, {}),
    ("export_reaches_a_program", "export VSH_X=1; sh -c 'echo $VSH_X'", "1\n",
     0, {}),
    ("unset_ends_an_export", "unset VSH_TEST_VAR; sh -c 'echo "
     "\"[$VSH_TEST_VAR]\"'", "[]\n", 0, {}),
    ("readonly_refuses", "readonly r=1; r=2; echo n", "", 2, {}),
    ("function_parameters", "f() { echo \"$# $1 $2\"; shift; echo \"$@\"; "
     "return 3; }; f a 'b c' d; echo $?", "3 a b c\nb c d\n3\n", 0, {}),
    ("function_exit_ends_the_line", "f() { exit 4; }; f; echo n", "", 4, {}),
    ("subshell_keeps_its_variables", "x=1; (x=2; exit 3); echo \"$? $x\"",
     "3 1\n", 0, {}),
    ("substitution_keeps_its_variables", "x=1; y=$(x=2; echo $x); echo $y $x",
     "2 1\n", 0, {}),
    # A redirect is the session directory's (#2199), so g1 lands in d.
    ("subshell_keeps_its_directory", "mkdir -p d; (cd d); pwd > g; cd d; pwd "
     "> g1; cd ..; [ \"$(cat g)\" != \"$(cat d/g1)\" ] && echo kept",
     "kept\n", 0, None),
    # gitea #2199: a program, a redirect, `./prog`, a pipeline's stage and a
    # job all run in the directory `cd` moved to, and a subshell's `cd` ends
    # with it.
    # An absolute-path program present on Linux and macOS (no /bin/touch on
    # macOS).
    ("cd_moves_a_program", "mkdir -p B; (cd B && /bin/sh -c ': > zz'); "
     "[ -f B/zz ] && [ ! -f zz ] && echo in", "in\n", 0, None),
    ("cd_moves_a_redirect", "mkdir -p B; (cd B && echo x > f); cat B/f; "
     "[ -f f ] || echo none", "x\nnone\n", 0, None),
    ("cd_moves_a_relative_program", "mkdir -p B; echo '#!/bin/sh' > B/p; "
     "echo 'echo ran \"$1\"' >> B/p; /bin/chmod +x B/p; cd B && ./p one",
     "ran one\n", 0, None),
    ("cd_moves_a_pipeline_and_a_job", "mkdir -p 'B c'; cd 'B c'; /bin/pwd | "
     "sed 's|.*/||'; /bin/sh -c 'basename \"$(pwd -P)\"' & wait",
     "B c\nB c\n", 0, None),
    # A subshell has a session of its own: a job's ending puts nothing back
    # over a later `cd`, and a stage's `cd` is the stage's.
    ("a_job_subshell_keeps_a_later_cd", "mkdir -p a; (sleep 0.3) & cd a; "
     "wait; /bin/pwd | sed 's|.*/||'", "a\n", 0, None),
    ("a_stage_cd_is_its_own", "mkdir -p a; p=$(/bin/pwd); cd a | /bin/cat; "
     "[ \"$(/bin/pwd)\" = \"$p\" ] && echo own", "own\n", 0, None),
    # A removed directory stays the session's: nothing falls back to the
    # process's directory.
    ("cd_into_a_removed_directory", "mkdir -p R; cd R && /bin/rmdir ../R; "
     "echo x > f; echo $?; cd ..; [ -f f ] || echo none", "1\nnone\n", 0,
     None),
    ("case_patterns", "for w in ab x.c ''; do case $w in a*|z) echo a;; "
     "*.[ch]) echo c;; '') echo e;; esac; done", "a\nc\ne\n", 0, {}),
    ("parameter_forms", "u=; s=v; echo \"${u:-d} ${s:+a} ${#s} ${z:=w} $z\"",
     "d a 1 w w\n", 0, {}),
    ("parameter_required", "echo \"${u:?gone}\"; echo n", "", 2, {}),
    ("glob_no_match_stays", "echo nomatch*.zz", "nomatch*.zz\n", 0, {}),
    ("test_reads_the_session_directory", "mkdir -p d2; echo x > d2/t.txt; cd "
     "d2; for f in *.txt; do [ -f \"$f\" ] && echo \"$f\"; done; cd ..",
     "t.txt\n", 0, None),
    ("job_status_and_id", "(exit 3) & j=$!; wait $j; echo \"$? ${j:+id}\"",
     "3 id\n", 0, {}),
    ("wait_for_none", "wait 99; echo $?", "127\n", 0, {}),
    ("refused_quoted_break", "for x in 1 2; do echo $x; \"break\"; done", "1\n",
     2, {}),
    ("refused_expanded_break", "b=break; while :; do $b; done", "", 2, {}),
    ("refused_quoted_continue", "while :; do 'continue'; done", "", 2, {}),
    ("refused_break_in_an_inner_condition", "for i in 1; do while break; do :; "
     "done; echo n; done", "", 2, {}),
    ("refused_continue_in_an_inner_condition", "for i in 1; do while continue; "
     "do :; done; echo n; done", "", 2, {}),
    ("refused_octal", "echo $((010))", "", 2, {}),
    ("refused_octal_variable", "x=010; echo $((x))", "", 2, {}),
    ("refused_paren_word", "echo a)", "", 2, {}),
    ("subshell", "( echo n )", "n\n", 0, {}),
    ("function_defined", "f() { echo n; }", "", 0, {}),
    ("refused_function_word", "function f", "", 2, {}),
    ("braces_group", "{ echo n; }", "n\n", 0, {}),
    ("case_one_line", "case a in a) echo n;; esac", "n\n", 0, {}),
    ("refused_tilde", "echo ~", "", 2, {}),
    ("refused_tilde_value", "x=~/y; echo n", "", 2, {}),
    ("tilde_quoted", "echo '~' a~", "~ a~\n", 0, {}),
    ("parens_quoted", "echo '(a)' \"b)\"", "(a) b)\n", 0, {}),
    ("compound_redirect", "if true; then echo n; fi > f", "", 0, {"f": "n\n"}),
    ("compound_pipe", "if true; then echo n; fi | cat", "n\n", 0, {}),
    ("not_a_compound", "! if true; then :; fi", "", 1, {}),
]

# (name, script, expected stdout, status)
SCRIPT_LANGUAGE_CASES = [
    ("lists", "lists.velosh",
     "3\n"
     "Commands:\nX\nY\nand\nor\nsemi\nstatus=1 $?\n"
     "3\n7\n"
     "after=6\n", 3),
    ("syntax_stops", "stops_at_syntax.velosh", "missing=127\n", 2),
    ("last_status", "last_status.velosh", "", 9),
    ("comments", "comments_only.velosh", "", 0),
]

# The fixtures `sh` must run to the same stdout and status, which is the claim
# this language makes. (name, script, status)
SCRIPT_SH_CASES = [
    ("variables", "variables.velosh", 0),
    ("compound", "compound.velosh", 4),
    ("builtins", "builtins.velosh", 0),
    ("functions", "functions.velosh", 0),
    ("case", "case.velosh", 0),
    ("subshells", "subshells.velosh", 0),
    ("params", "params.velosh", 2),
    ("export", "export.velosh", 2),
    ("globs", "globs.velosh", 0),
    ("jobs", "jobs.velosh", 0),
    ("kill", "kill.velosh", 0),
    ("kill_async_int", "kill_async_int.velosh", 0),
    ("foreground_sigint", "foreground_sigint.velosh", 0),
    ("wc", "wc.velosh", 0),
    ("multiline", "multiline.velosh", 0),
]

# What strict POSIX sh refuses that other shells take: each a syntax error of
# one line, status 2, that runs nothing. (name, line)
STRICT_POSIX_CASES = [
    ("local", "local x=1; echo n"),
    ("double_bracket", "[[ 1 ]]; echo n"),
    ("array", "a=(1 2); echo n"),
    ("array_index", "echo ${a[0]}; echo n"),
    ("function_word", "function f { echo n; }"),
    ("source", "source x; echo n"),
    ("double_equals_bracket", "[ a == a ]; echo n"),
    ("double_equals_test", "test a == a; echo n"),
    ("declare", "declare x=1; echo n"),
    ("backquote", "echo `echo n`"),
    ("heredoc", "cat <<x"),
    ("return_outside", "return 1; echo n"),
]

# Scripts shellcheck refuses too, so they are no fixture under tests/.
# (name, text, expected stdout, status)
SCRIPT_REFUSED_CASES = [
    ("open_if", "echo a\nif true; then\n    echo n\n", "a\n", 2),
    ("open_for", "for x in a; do\n    echo n\n", "", 2),
    ("body_error_runs_nothing", "echo a\nfor x in a; do\n    echo n\n"
     "    | cat\ndone\necho n\n", "a\n", 2),
    ("expansion_error_stops", "echo a\necho $((1 / 0))\necho n\n", "a\n", 2),
    ("open_quote_past_the_cap", "echo a\necho '" + ("y" * 200 + "\n") * 170
     + "'\necho n\n", "a\n", 2),
    ("long_body_line", "for x in a; do\n    echo " + "x" * 300 + "\ndone\n",
     "velo: line too long (limit 255 bytes)\n", 2),
]

# Bytes that must not pile up in the process: the stages stream, and a stopped
# reader stops its writer. A row's bound is the SAME backend's peak on a
# trivial program (`echo y`, measured in the same run) plus this allowance:
# the baseline holds the VM's own image of vsh with the term and tui modules
# and, for native, the runner's own peak (wait4 reports it as the child's
# floor), so the bound moves with them and never with the program. Honest rows grow
# under 8 MiB over it; a stream that piles up grows by tens or hundreds.
PIPE_RSS_GROWTH_KB = 24 * 1024
PIPE_RSS_CASES = [
    ("yes_head", "yes | head -n 1", "y\n"),
    ("yes_head_wc", "yes | head -n 3000000 | wc -l", "3000000\n"),
    ("cat_big_wc", "cat big.txt | wc -l", "8000000\n"),
    # A device has no newline to stop at: `cat` must not look for one.
    ("cat_zero_flat", "cat /dev/zero | head -c 30000000 | wc -b",
     "30000000\n"),
    # A loop keeps nothing of a pass, for or while, however long it runs.
    ("loops_flat", "l='a a a a a a a a'; l=\"$l $l $l $l\"; l=\"$l $l $l $l\"; "
     "m=\"$l $l $l $l\"; for a in $m; do for b in $l; do x=$a$b; : $x; done; "
     "done; echo y", "y\n"),
    # sed keeps nothing of a line once it is done (gitea #968): before, each
    # line held about 0.7 KB natively and 0.6 KB on the VM until the end.
    ("sed_lines_flat", "head -n 200000 big.txt | sed 's/0/x/' | wc -l",
     "200000\n"),
    # `$` holds each line back for the next (gitea #1062: carried, not kept)
    ("sed_last_line_flat", "head -n 1000000 big.txt | sed -n '$p'",
     "0123456789\n"),
]

# Scripts whose memory must stay flat, run as files on both backends:
# (name, text, expected stdout). A word read in time quadratic in its length
# took a gigabyte at 30 KB; a script that kept each statement's parse and run
# took 150 MB at 10000 lines (5000 here), and one that held each multi-line
# compound whole took 30 KB apiece. The bound is the baseline's plus
# PIPE_RSS_GROWTH_KB.
SCRIPT_RSS_CASES = [
    ("open_quote_near_the_cap",
     "x='" + ("y" * 200 + "\n") * 150 + "'\necho ${#x}\n", "30150\n"),
    ("long_script_of_simple_lines", "echo hello world\n" * 5000,
     "hello world\n" * 5000),
    # A compound over several lines is held as text while it is small and
    # parsed in a task of its own, so a script keeps ~5 KB of it, not ~30.
    ("long_script_of_compounds", "if true; then\n    echo a\nfi\n" * 3000,
     "a\n" * 3000),
]


# What runs on Windows: no `sh`, `tr` or `yes` there. A program is `cmd`, velo
# itself, which CreateProcess finds beside the running binary, or
# `findstr /r "^"`, which copies every line (wine's findstr needs the /r). Not
# `sort`: it reads an even-length ASCII input as UTF-16 when IsTextUnicode says
# so, and LF-only text such as "a\nb\nc\n" is even more often than CRLF text.
# A job that really waits (a job's stdin is at EOF, which ends `pause`; `ping`
# is a table row, so cmd runs the program). The second command gives the first
# time to start.
WIN_JOB = ('cmd /c "ping -n 30 127.0.0.1" > /dev/null & '
           'cmd /c "ping -n 2 127.0.0.1" > /dev/null; ')


SLOT_PROGRAM = ('"""A File slot reaches a program."""\nimport subprocess\n\n'
                'task main() -> int ! IoError:\n'
                '    """Prints round a command."""\n'
                '    f = open("slot.txt", "w") !\n    set_stdout(f)\n'
                '    print("first")\n'
                '    rc = subprocess.call(["cmd", "/c", "echo second"]) !\n'
                '    print("third")\n'
                '    match rc:\n'
                '        case subprocess.Exited(code):\n'
                '            return code\n'
                '    return 1\n')


def _pipe_prepare(d):
    for name, text in PIPE_FIX.items():
        with open(os.path.join(d, name), "w", encoding="utf-8") as f:
            f.write(text)
    with open(os.path.join(d, "g"), "w", encoding="utf-8") as f:
        f.write("before\n")
    for name in ("f", "g1"):
        path = os.path.join(d, name)
        if os.path.exists(path):
            os.remove(path)


def _pipe_env():
    """What a row's run sees: one variable that is exported, for `$name`."""
    return dict(os.environ, VSH_TEST_VAR="seen")


def shell_backends():
    """The backends the shell rows run on: the VM-hosted shell calls its host
    through @extern, so a build without libffi runs the native shell only."""
    return ("native", "vm") if common.HAVE_FFI else ("native",)


def _pipe_argv(binary, vsh, backend, line):
    if backend == "native":
        return [binary, "--quiet", "--cores", "2", "--shell-cmd", line]
    return [binary, "--quiet", vsh, "-c", line]


def _script_argv(binary, vsh, backend, path):
    if backend == "native":
        return [binary, "--quiet", "--cores", "2", path]
    return [binary, "--quiet", vsh, "-f", path]


def _write_debuggee(tmp):
    """A program a `dbg run` row stops at its first line; its path. (`dbg run`
    on a file it cannot read still exits 0, so a row must write its own.)"""
    prog = os.path.join(tmp, "debuggee.velo")
    with open(prog, "w", encoding="utf-8") as f:
        f.write('"""A debuggee."""\n\ntask main() -> int:\n'
                '    """Stops at its first line."""\n    return 0\n')
    return prog


def _script_rows(binary, vsh, tmp):
    """`.velosh` files through vsh, on both backends. Failed rows' count."""
    failures = 0
    over = "echo " + "x" * 300
    crlf = os.path.join(tmp, "crlf.velosh")
    with open(crlf, "w", encoding="utf-8", newline="") as f:
        f.write("echo a\r\n\r\necho b\r\n")
    long_path = os.path.join(tmp, "long.velosh")
    with open(long_path, "w", encoding="utf-8") as f:
        f.write(f"{over}\necho kept\n")
    missing = os.path.join(tmp, "missing.velosh")
    # A compound of many short lines: its re-reading is bounded by work, not
    # only bytes, so it ends well inside the row's clock on both backends.
    many = os.path.join(tmp, "many_lines.velosh")
    with open(many, "w", encoding="utf-8") as f:
        f.write("if true; then\n" + "  x=1\n" * 1000 + "fi\necho done\n")
    rows = [(n, str(SCRIPT_DIR / f), o, s)
            for n, f, o, s in SCRIPT_LANGUAGE_CASES]
    rows.append(("crlf", crlf, "a\nb\n", 0))
    rows.append(("over_long_refused", long_path,
                 "velo: line too long (limit 255 bytes)\nkept\n", 0))
    rows.append(("missing", missing, "", 1))
    rows.append(("compound_of_many_lines", many, "done\n", 0))
    for n, text, o, status in SCRIPT_REFUSED_CASES:
        path = os.path.join(tmp, f"{n}.velosh")
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
        rows.append((n, path, o, status))
    prog = _write_debuggee(tmp)
    left = os.path.join(tmp, "left.velosh")
    with open(left, "w", encoding="utf-8") as f:
        f.write(f"dbg run {prog} > /dev/null\n")
    for backend in shell_backends():
        for name, path, want, status in rows:
            _pipe_prepare(tmp)
            try:
                r = run_capped(_script_argv(binary, vsh, backend, path),
                               input="", cwd=tmp, timeout=t(30), **TEXT_UTF8)
            except subprocess.TimeoutExpired:
                print(f"❌ {backend} script {name} ({timeout_note(30)})")
                failures += 1
                continue
            errs = []
            if r.returncode != status:
                errs.append(f"status {r.returncode}, want {status}")
            if r.stdout != want:
                errs.append(f"stdout {r.stdout!r}, want {want!r}")
            print(("✅" if not errs else "❌") + f" {backend} script {name}")
            if errs:
                failures += 1
                for e in errs:
                    print(f"   -> {e}")
                print(f"   --- stderr ---\n{r.stderr.strip()[-400:]}")
    # A debuggee a script leaves behind, and one run from a stage: the process
    # winds it down rather than hang on its thread (native only: the VM's run
    # has no C main behind it).
    for name, argv in (
            ("dbg_left_running", [binary, "--quiet", left]),
            ("dbg_in_a_stage", [binary, "--quiet", "--cores", "2",
                                "--shell-cmd", f"dbg run {prog} | cat"])):
        try:
            r = run_capped(argv, input="", cwd=tmp, timeout=t(30), **TEXT_UTF8)
            ok = (r.returncode == 0 and "winding down the debuggee"
                  in r.stdout + r.stderr)
        except subprocess.TimeoutExpired:
            r, ok = None, False
        print(("✅" if ok else "❌") + f" script {name}")
        if not ok:
            failures += 1
            if r is not None:
                print(f"   -> status {r.returncode}\n{r.stdout}{r.stderr}")
    return failures


def _device_root_row(binary, vsh, tmp):
    """A file root fences files, not the four devices, on either backend."""
    box = os.path.join(tmp, "box")
    os.makedirs(box, exist_ok=True)
    # A root runs no program, and a refused `head` says so on its stdout.
    line = ("head -c 4 /dev/zero | wc -b; echo x > /dev/null; "
            "cat /dev/null; echo $?; cat ../in.txt; echo $?; cat /etc/hostname;"
            " echo $?")
    want = ("4\n0\ncat: ../in.txt: unable to open file\n1\n"
            "cat: /etc/hostname: unable to open file\n1\n")
    failures = 0
    for backend, argv in (
            ("native", [binary, "--quiet", "--cores", "2", "--file-root", box,
                        "--shell-cmd", line]),
            ("vm", [binary, "--quiet", "--file-root", box, vsh, "-c", line])):
        if backend not in shell_backends():
            continue
        r = run_capped(argv, input="", cwd=tmp, timeout=t(30), **TEXT_UTF8)
        ok = r.returncode == 0 and r.stdout == want
        print(("✅" if ok else "❌") + f" {backend} devices_under_a_root")
        if not ok:
            failures += 1
            print(f"   -> status {r.returncode}\n{r.stdout}{r.stderr[-300:]}")
    return failures


# The rows whose reference cannot be the macOS host's, and why.
SH_ROWS_NOT_ON_DARWIN = {
    "kill": "the shell numbers signals as Linux does, the host sh as macOS",
    "wc": "the host sh runs BSD wc, whose columns differ",
}


def _reference_sh():
    """The POSIX sh the rows agree with: dash, as /bin/sh is on the Linux
    reference. macOS's /bin/sh is bash; there dash must be installed."""
    if sys.platform == "darwin":
        return shutil.which("dash")
    return "sh"


def _sh_rows(binary, vsh, tmp):
    """Each fixture of SCRIPT_SH_CASES under `sh` and through vsh on each
    backend: the same."""
    failures = 0
    ref = _reference_sh()
    for name, script, status in SCRIPT_SH_CASES:
        path = str(SCRIPT_DIR / script)
        why = (SH_ROWS_NOT_ON_DARWIN.get(name) if sys.platform == "darwin"
               else None)
        if ref is None or why is not None:
            print(f"⏭  sh agrees {name} ("
                  + (why or "no dash: brew install dash") + ")")
            continue
        r = run_capped([ref, path], input="", cwd=tmp, timeout=t(30),
                       **TEXT_UTF8)
        for backend in shell_backends():
            n = run_capped(_script_argv(binary, vsh, backend, path), input="",
                           cwd=tmp, timeout=t(30), **TEXT_UTF8)
            errs = []
            if r.returncode != status:
                errs.append(f"sh status {r.returncode}, want {status}")
            if (r.returncode, r.stdout) != (n.returncode, n.stdout):
                errs.append(f"vsh {n.returncode} {n.stdout!r}, sh "
                            f"{r.returncode} {r.stdout!r}")
            print(("✅" if not errs else "❌") + f" {backend} sh agrees {name}")
            for e in errs:
                failures += 1
                print(f"   -> {e}")
    return failures


def _strict_rows(binary, vsh, tmp):
    """STRICT_POSIX_CASES on both backends: status 2, one stderr line, no
    stdout."""
    failures = 0
    for backend in shell_backends():
        for name, line in STRICT_POSIX_CASES:
            r = run_capped(_pipe_argv(binary, vsh, backend, line), input="",
                           cwd=tmp, timeout=t(30), **TEXT_UTF8)
            lines = r.stderr.strip().splitlines()
            ok = (r.returncode == 2 and r.stdout == "" and len(lines) == 1
                  and "syntax error" in lines[0])
            print(("✅" if ok else "❌") + f" {backend} strict_{name}")
            if not ok:
                failures += 1
                print(f"   -> status {r.returncode} {r.stdout!r} {r.stderr!r}")
    return failures


def _glob_root_row(binary, vsh, tmp):
    """A glob under --file-root lists the root, with its dotfile rule, and a
    path outside it matches nothing."""
    box = os.path.join(tmp, "globbox")
    os.makedirs(os.path.join(box, "sub"), exist_ok=True)
    for name in ("b.txt", "a.txt", ".dot.txt", "sub/c.txt"):
        with open(os.path.join(box, name), "w", encoding="utf-8") as f:
            f.write("x\n")
    line = "echo *.txt; echo .*.txt; echo */*; echo ../*.velosh /etc/pass*"
    want = "a.txt b.txt\n.dot.txt\nsub/c.txt\n../*.velosh /etc/pass*\n"
    failures = 0
    for backend, argv in (
            ("native", [binary, "--quiet", "--cores", "2", "--file-root", box,
                        "--shell-cmd", line]),
            ("vm", [binary, "--quiet", "--file-root", box, vsh, "-c", line])):
        if backend not in shell_backends():
            continue
        r = run_capped(argv, input="", cwd=tmp, timeout=t(30), **TEXT_UTF8)
        ok = r.returncode == 0 and r.stdout == want
        print(("✅" if ok else "❌") + f" {backend} glob_under_a_root")
        if not ok:
            failures += 1
            print(f"   -> status {r.returncode} {r.stdout!r}\n{r.stderr[-300:]}")
    return failures


def _quiet_rows(binary, tmp):
    """A run's stderr is the program's: the engine's notices stay off it unless
    info was asked for, by the flag or the environment, in the shell and in a
    plain `velo prog.velo` alike (the default level is warning)."""
    script = os.path.join(tmp, "quiet.velosh")
    with open(script, "w", encoding="utf-8") as f:
        f.write("echo hi\n")
    prog = os.path.join(tmp, "quiet.velo")
    with open(prog, "w", encoding="utf-8") as f:
        f.write('"""Quiet."""\n\ntask main() -> int:\n    """Runs."""\n'
                '    return 0\n')
    shell = [binary, "--cores", "2"]
    rows = [
        ("quiet_shell_cmd", shell + ["--shell-cmd", "echo hi"], "hi\n", None,
         False),
        ("quiet_script", shell + [script], "hi\n", None, False),
        ("quiet_repl", shell + ["--shell"], None, "echo hi\nexit\n", False),
        ("quiet_flag_info_brings_the_lines_back",
         shell + ["--log-level", "info", "--shell-cmd", "echo hi"], "hi\n",
         None, True),
        ("quiet_env_info_brings_the_lines_back",
         shell + ["--shell-cmd", "echo hi"], "hi\n", "env", True),
        ("quiet_script_flag_info", shell + ["--log-level", "info", script],
         "hi\n", None, True),
        ("quiet_repl_flag_info", shell + ["--log-level", "info", "--shell"],
         None, "echo hi\nexit\n", True),
        ("quiet_flag_warning_stays_quiet",
         shell + ["--log-level", "warning", "--shell-cmd", "echo hi"], "hi\n",
         None, False),
        ("quiet_program_by_default", [binary, prog], "", None, False),
        ("quiet_program_flag_info", [binary, "--log-level", "info", prog], "",
         None, True),
        ("quiet_program_env_info", [binary, prog], "", "env", True),
        ("quiet_program_q_beats_env_info", [binary, "-q", prog], "", "env",
         False),
    ]
    failures = 0
    for name, argv, want_out, feed, notices in rows:
        env = dict(os.environ, VELO_LOG_LEVEL="info") if feed == "env" else \
            {k: v for k, v in os.environ.items() if k != "VELO_LOG_LEVEL"}
        r = run_capped(argv, input="" if feed in (None, "env") else feed,
                       cwd=tmp, env=env, timeout=t(30), empty_ok=True,
                       **TEXT_UTF8)
        has = "Initialization completed" in r.stderr
        errs = []
        if r.returncode != 0:
            errs.append(f"status {r.returncode}")
        if want_out is not None and r.stdout != want_out:
            errs.append(f"stdout {r.stdout!r}, want {want_out!r}")
        if notices != has:
            errs.append(f"notices {'missing' if notices else 'on stderr'}: "
                        f"{r.stderr[-200:]!r}")
        # A host stall of the process is no notice of its own: the scheduler's
        # slice watchdog may WARN on a loaded box.
        own = "\n".join(line for line in r.stderr.splitlines()
                        if "watchdog: task" not in line).strip()
        if not notices and own:
            errs.append(f"stderr {r.stderr[-200:]!r}, want none")
        print(("✅" if not errs else "❌") + f" {name}")
        for e in errs:
            failures += 1
            print(f"   -> {e}")
    return failures


def _vm_cores_row(binary, vsh, tmp):
    """A VM-hosted shell is told the VM's cores: `proc 1` is no scheduler on
    one core and a scheduler under `--cores 2`. Failed rows' count."""
    if "vm" not in shell_backends():
        return 0
    errs = []
    for extra, want in (([], 1), (["--cores", "2"], 0)):
        r = run_capped([binary, "--quiet", *extra, vsh, "-c",
                        "proc 1 > /dev/null"], input="", cwd=tmp,
                       timeout=t(30), **TEXT_UTF8)
        if r.returncode != want:
            errs.append(f"proc 1 {extra}: status {r.returncode}, want {want}")
    print(("✅" if not errs else "❌") + " vm proc_follows_cores")
    for e in errs:
        print(f"   -> {e}")
    return 1 if errs else 0


# The programs the kill and job rows leave to the launcher's TERM: sleeps far
# longer than _outlives' guard, unique to this run so another clone's run of
# the same rows is not found.
KILL_SLEEP = f"300.{os.getpid() % 900 + 100}"
JOB_SLEEP = f"301.{os.getpid() % 900 + 100}"


def _outlives(pattern):
    """The pids `pgrep -f` @p pattern still finds once the launcher's TERM, sent
    as the job ended, has had a hang guard's time to land; "" when none. The
    guard stays well under the programs' sleep."""
    deadline = time.monotonic() + min(t(10), 60)
    while True:
        r = run_capped(["pgrep", "-f", pattern], input="", timeout=t(30),
                       empty_ok=True, **TEXT_UTF8)
        if r.returncode not in (0, 1):
            return f"pgrep failed: {r.returncode}"
        stray = r.stdout.strip()
        if not stray or time.monotonic() >= deadline:
            return stray
        time.sleep(0.02)


def _kill_rows(binary, tmp):
    """`kill` stops a program a job ran, and the table has no `info`."""
    failures = 0
    errs = []
    r = run_capped([binary, "--quiet", "--cores", "2", "--shell-cmd", "help"],
                   input="", cwd=tmp, timeout=t(30), **TEXT_UTF8)
    lines = r.stdout.splitlines()
    if any(line.startswith("  info") for line in lines):
        errs.append("help lists info")
    if not any(line.startswith("  kill ") for line in lines):
        errs.append("help does not list kill")
    # `info` is no row: with nothing on PATH it is no command at all.
    empty = os.path.join(tmp, "empty_path")
    os.makedirs(empty, exist_ok=True)
    r = run_capped([binary, "--quiet", "--cores", "2", "--shell-cmd",
                    "info 1"], input="", cwd=tmp, env=dict(os.environ,
                    PATH=empty), timeout=t(30), empty_ok=True, **TEXT_UTF8)
    if r.returncode != 127:
        errs.append(f"info is a command: status {r.returncode}")
    # The program is stopped, not just the job: nothing named so outlives it.
    r = run_capped([binary, "--quiet", "--cores", "2", "--shell-cmd",
                    f"sleep {KILL_SLEEP} & kill $!; wait $!; echo $?"],
                   input="", cwd=tmp, timeout=t(30), **TEXT_UTF8)
    if (r.returncode, r.stdout) != (0, "143\n"):
        errs.append(f"kill $!: {r.returncode} {r.stdout!r}")
    stray = _outlives(f"sleep {KILL_SLEEP}")
    if stray:
        errs.append(f"the killed job's program outlived it: {stray}")
    print(("✅" if not errs else "❌") + " kill_stops_the_program")
    for e in errs:
        failures += 1
        print(f"   -> {e}")
    return failures


def _jobs_leak_row(binary, tmp):
    """Forty jobs leave no descriptor or thread behind them, and a script that
    ends with a job running waits for none and stops it. `ls` is a module, so
    it lists this process's /proc entries, from a thread of its own each time.
    """
    errs = []
    if not os.path.isdir("/proc/self/fd"):
        print("⏭  jobs_leave_nothing (no /proc)")
        return 0
    script = os.path.join(tmp, "jobs_leak.velosh")
    # A stage's thread frees itself as it ends, so each count polls (200
    # samples 50 ms apart, about 10 s or more) instead of guessing a delay:
    # the first until two samples agree, the second until it is back at the
    # first or the poll runs out. It reports the last sample, so the check
    # stays exact.
    sample = ("    ls /proc/self/fd > fds.txt\n    ls /proc/self/task > "
              "tasks.txt\n    f=$(wc -l < fds.txt)\n"
              "    t=$(wc -l < tasks.txt)\n")
    poll = ("i=0\nwhile [ $i -lt 200 ]; do\n" + sample + "    if %s; then\n"
            "        break\n    fi\n    pf=$f\n    pt=$t\n"
            "    i=$((i + 1))\n    sleep 0.05\ndone\n"
            'echo "$f"\necho "$t"\n')
    settle = "pf=-1\npt=-1\n" + poll % '[ "$f" = "$pf" ] && [ "$t" = "$pt" ]'
    back = poll % '[ "$f" -le "$bf" ] && [ "$t" -le "$bt" ]'
    with open(script, "w", encoding="utf-8") as f:
        f.write("sleep 0 & wait\n" + settle + "bf=$f\nbt=$t\n"
                "i=0\nwhile [ $i -lt 40 ]; do\n    (exit 1) &\n"
                "    i=$((i + 1))\ndone\nwait\n" + back)
    r = run_capped([binary, "--quiet", "--cores", "2", script], input="",
                   cwd=tmp, timeout=t(60), **TEXT_UTF8)
    counts = r.stdout.split()
    if r.returncode != 0 or len(counts) != 4:
        errs.append(f"status {r.returncode} {r.stdout!r} {r.stderr[-200:]!r}")
    elif int(counts[2]) > int(counts[0]) or int(counts[3]) > int(counts[1]):
        errs.append(f"fds, threads {counts[:2]} after one job, {counts[2:]} "
                    "after forty more")
    # A job still running at the end is stopped, not waited for.
    left = os.path.join(tmp, "jobs_left.velosh")
    with open(left, "w", encoding="utf-8") as f:
        f.write(f"sleep {JOB_SLEEP} &\necho started\n")
    try:
        # A run that waited for the job meets the guard, far short of it.
        r = run_capped([binary, "--quiet", "--cores", "2", left], input="",
                       cwd=tmp, timeout=t(60), **TEXT_UTF8)
        if r.returncode != 0 or r.stdout != "started\n":
            errs.append(f"a running job held the end: {r.returncode} "
                        f"{r.stdout!r}")
    except subprocess.TimeoutExpired:
        errs.append("a running job held the end")
    stray = _outlives(f"sleep {JOB_SLEEP}")
    if stray:
        errs.append(f"the job's program outlived the script: {stray}")
    print(("✅" if not errs else "❌") + f" jobs_leave_nothing {counts}")
    for e in errs:
        print(f"   -> {e}")
    return len(errs)


def _session_row(binary, tmp):
    """`$?` and an `exit` that a list runs, through the client and server."""
    script = ("false; echo $?\nversion\necho $?\nsh -c 'exit 2'\n"
              "# a comment leaves it\necho $?\necho done; exit\necho never\n")
    r = run_capped([binary, "--shell", "--quiet"], input=script, cwd=tmp,
                   timeout=t(60), **TEXT_UTF8)
    errs = []
    if r.returncode != 0:
        errs.append(f"status {r.returncode}")
    pos = 0
    for want in (r"^(?:velo> )*1$", r"Velo version \d", r"^(?:velo> )*0$",
                 r"^(?:velo> )*2$", r"^(?:velo> )*done$"):
        m = re.compile(want, re.MULTILINE).search(r.stdout, pos)
        if m is None:
            errs.append(f"missing or out of order: /{want}/")
        else:
            pos = m.end()
    if "never" in r.stdout:
        errs.append("a line after `exit` ran")
    print(("✅" if not errs else "❌") + " session_status_and_exit")
    for e in errs:
        print(f"   -> {e}\n   {r.stdout!r}")
    return len(errs)


def _session_jobs_row(binary, tmp):
    """A job its line's end stopped has a status a later line's `wait` takes."""
    script = "sleep 3 & sleep 0.3\nwait\necho waited=$?\nexit\n"
    try:
        r = run_capped([binary, "--shell", "--quiet"], input=script, cwd=tmp,
                       timeout=t(30), **TEXT_UTF8)
        ok = "waited=0" in r.stdout and r.returncode == 0
        out = r.stdout[-300:]
    except subprocess.TimeoutExpired:
        ok, out = False, timeout_note(30)
    print(("✅" if ok else "❌") + " session_wait_after_a_stopped_job")
    if not ok:
        print(f"   -> {out!r}")
    return 0 if ok else 1


def _session_open_cap_row(binary, tmp):
    """A quote left open past the cap is dropped with the lines it swallows, and
    the session goes on after the line that closes it."""
    body = "x" * 100 + "\n"
    script = ("echo 'start\n" + body * 400 + "echo SHOULD_NOT_RUN'\n"
              "echo after=$?\nexit\n")
    try:
        r = run_capped([binary, "--shell", "--quiet"], input=script, cwd=tmp,
                       timeout=t(30), **TEXT_UTF8)
        out = r.stdout
        ok = ("SHOULD_NOT_RUN" not in out and "after=" in out and
              "dropped" in r.stderr)
    except subprocess.TimeoutExpired:
        ok, out = False, timeout_note(30)
    print(("✅" if ok else "❌") + " session_open_quote_past_the_cap")
    if not ok:
        print(f"   -> {out[-300:]!r}")
    return 0 if ok else 1


def _session_vars_row(binary, tmp):
    """A variable lasts for a session, and a compound must end on its line."""
    script = ("x=kept\necho one=$x\necho two=$x\n"
              "if true; then\necho after=$?\n"
              "for i in 1 2; do echo i=$i$x; done\n"
              "exit\n")
    r = run_capped([binary, "--shell", "--quiet"], input=script, cwd=tmp,
                   timeout=t(60), **TEXT_UTF8)
    errs = []
    for want in ("one=kept", "two=kept", "after=2", "i=1kept", "i=2kept"):
        if want not in r.stdout:
            errs.append(f"no {want}: {r.stdout[-300:]!r}")
    print(("✅" if not errs else "❌") + " session_variables")
    for e in errs:
        print(f"   -> {e}")
    return len(errs)


def _session_prompt_row(binary, tmp):
    """The REPL's prompt is `[shell] prompt` of velo.toml: a `VELO_CONFIG`
    file sets it, `VELO_CONFIG=none` ignores the user's file, and a file that
    does not decode is told of once while the default prompt is used."""
    home = os.path.join(tmp, "prompt_cfg")
    os.makedirs(os.path.join(home, "velo"), exist_ok=True)
    with open(os.path.join(home, "velo", "velo.toml"), "w",
              encoding="utf-8") as f:
        f.write('[shell]\nprompt = "user> "\n')
    with open(os.path.join(tmp, "prompt_a.toml"), "w", encoding="utf-8") as f:
        f.write('[shell]\nprompt = "λ "\n')
    with open(os.path.join(tmp, "prompt_bad.toml"), "w",
              encoding="utf-8") as f:
        f.write('[shell]\npromt = "x"\n')
    user_var = "APPDATA" if os.name == "nt" else "XDG_CONFIG_HOME"
    errs = []
    for name, config, want, said in (
            ("file", "prompt_a.toml", "λ hi\n", ""),
            ("none", "none", "velo> hi\n", ""),
            ("bad", "prompt_bad.toml", "velo> hi\n",
             "velo: prompt_bad.toml:2:1: shell.promt: unknown key; "
             "did you mean prompt?\n")):
        env = {k: v for k, v in os.environ.items() if k != "VELO_LOG_LEVEL"}
        env.update({"VELO_CONFIG": config, user_var: home})
        try:
            r = run_capped([binary, "--shell"], input="echo hi\nexit\n",
                           cwd=tmp, env=env, timeout=t(30), **TEXT_UTF8)
        except subprocess.TimeoutExpired:
            errs.append(f"{name}: {timeout_note(30)}")
            continue
        if r.returncode != 0:
            errs.append(f"{name}: exit {r.returncode}")
        if want not in r.stdout or "user> " in r.stdout:
            errs.append(f"{name}: {r.stdout[-200:]!r}")
        # A loaded host's scheduler watchdog may warn; the row judges the
        # shell's own lines.
        own = "".join(l for l in r.stderr.splitlines(True)
                      if "watchdog: task" not in l)
        if own != said:
            errs.append(f"{name}: stderr {r.stderr!r}")
    print(("✅" if not errs else "❌") + " session_prompt_from_velo_toml")
    for e in errs:
        print(f"   -> {e}")
    return len(errs)


def _pid_alive(path):
    with open(path, encoding="utf-8") as f:
        pid = int(f.read())
    try:
        os.kill(pid, 0)
        return True
    except ProcessLookupError:
        return False


def _gone_soon(path):
    """The launcher's tree stop takes a grace; it is bounded, so wait it out."""
    deadline = time.monotonic() + t(10)
    while _pid_alive(path) and time.monotonic() < deadline:
        time.sleep(0.02)
    return not _pid_alive(path)


def _read_to(stream, word):
    """Reads lines to the first holding `word`, which is the ready signal."""
    seen = []
    while True:
        raw = stream.readline(4096)
        if not raw:
            return False, seen
        seen.append(raw)
        if word in raw:
            return True, seen


def _tail_of(stream):
    """All of a stream, keeping the end: a flood must not pile up here."""
    tail = ""
    while True:
        chunk = stream.read(65536)
        if not chunk:
            return tail
        tail = (tail + chunk)[-8192:]


PROMPT = "velo> "


def _read_chars_to(stream, text):
    """Reads to the end of the first @p text, which need not end a line (a
    prompt does not); False at EOF."""
    tail = ""
    while not tail.endswith(text):
        c = stream.read(1)
        if not c:
            return False
        tail = (tail + c)[-len(text):]
    return True


def _kill_group(pid):
    # A group left with only zombies is ESRCH on Linux and EPERM on macOS.
    try:
        os.killpg(pid, signal.SIGKILL)
    except (ProcessLookupError, PermissionError):
        pass


# On stderr, so a pipeline's next stage does not swallow it. A session's rows
# read stderr with stdout, as a terminal shows both.
READY_COMMAND = "sh -c 'echo $$ > pid; echo ready 1>&2; exec sleep 100'"
# (name, a line that says `ready` and then stays, whether it holds a program)
INTERRUPT_LINES = [
    ("a_command", READY_COMMAND, True),
    # Only the line's cancel can end this one: the signal itself cannot.
    ("a_command_that_ignores_it", "sh -c 'trap \"\" INT; echo $$ > pid; "
     "echo ready 1>&2; exec sleep 100'", True),
    ("a_command_in_a_pipeline", READY_COMMAND + " | cat | wc -l", True),
    ("tasks", "echo ready; yes | cat | cat > /dev/null", False),
    ("a_list", READY_COMMAND + "; echo never", True),
    ("a_loop", "while :; do " + READY_COMMAND + "; echo never; done", True),
    # Nothing owes the pipe's EOF here: the server has to let go.
    ("a_background_child", "sh -c 'sleep 20 & echo ready 1>&2; sleep 21'",
     False),
    # A module stage writing to the line's own pipe, which the server drains.
    ("a_flood", "echo ready; cat fifo | cat", False),
]
# Lines whose work is a stage's thread, which must be gone when the line is,
# with no pipe's EPIPE to end it. (name, line, whether the line says `ready`,
# whether its stage waits in the kernel)
STAGE_INTERRUPT_LINES = [
    ("a_stage_that_never_fails", "echo ready; cat /dev/urandom > /dev/null",
     True, False),
    # A plain line: a row that can wait goes where a Ctrl-C reaches it.
    ("a_plain_read_that_waits", "cat quiet", False, True),
    ("a_stage_in_a_read", "echo ready; cat quiet > /dev/null", True, True),
    # It holds none of the line's pipe, so the line's EOF does not wait for it.
    ("a_stage_with_no_output", "echo ready; cat /dev/urandom > /dev/null 2>&1",
     True, False),
    ("a_stage_on_a_full_pipe", "echo ready; cat /dev/urandom | sleep 100",
     True, True),
]
# What a stage's thread names itself (module_stage.c), so a row counts a
# line's stages alone, whatever else the session starts.
STAGE_THREAD = "velo-stage"


def _stage_threads(pgid):
    """The states (`R`, `S`, ...) of the stage threads in group `pgid`."""
    states = []
    for name in os.listdir("/proc"):
        if not name.isdigit():
            continue
        try:
            if os.getpgid(int(name)) != pgid:
                continue
            tids = os.listdir(f"/proc/{name}/task")
        except OSError:
            continue
        for tid in tids:
            try:
                with open(f"/proc/{name}/task/{tid}/stat",
                          encoding="utf-8") as f:
                    stat = f.read()
            except OSError:
                continue  # The thread has gone.
            comm = stat[stat.index("(") + 1:stat.rindex(")")]
            if comm == STAGE_THREAD:
                states.append(stat[stat.rindex(")") + 2])
    return states


def _until(pred, secs):
    """Polls @p pred until it holds; False once @p secs (a hang guard) pass."""
    deadline = time.monotonic() + secs
    while not pred():
        if time.monotonic() >= deadline:
            return False
        time.sleep(0.01)
    return True


def _stage_interrupt_row(binary, tmp, name, line, says_ready, waits):
    """Ctrl-C on a line that runs on a stage's thread: `$?` is 130, and the
    thread is gone, on the session that goes on. The Ctrl-C comes once a
    stage runs, and with @p waits once one sleeps."""
    p = subprocess.Popen([binary, "--shell", "--quiet"], cwd=tmp,
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, start_new_session=True,
                         **TEXT_UTF8)
    errs = []
    guard = threading.Timer(t(30), _kill_group, (p.pid,))
    guard.daemon = True
    guard.start()
    try:
        p.stdin.write("echo up\n")
        p.stdin.flush()
        _read_to(p.stdout, "up")
        p.stdin.write(line + "\n")
        p.stdin.flush()
        if says_ready:
            _read_to(p.stdout, "ready")
        def up():
            states = _stage_threads(p.pid)
            return bool(states) and (not waits or "S" in states)
        if not _until(up, t(20)):
            errs.append(f"no stage {'in a wait' if waits else 'ran'}")
        os.killpg(p.pid, signal.SIGINT)
        p.stdin.write("echo status=$?\n")
        p.stdin.flush()
        done, seen = _read_to(p.stdout, "status=")
        if not done or "status=130" not in seen[-1]:
            errs.append(f"no status=130: {seen[-3:]}")
        if not _until(lambda: not _stage_threads(p.pid), t(20)):
            errs.append(f"{len(_stage_threads(p.pid))} stage threads left")
        p.stdin.write("exit\n")
        p.stdin.close()
        _tail_of(p.stdout)
        p.wait()
        if p.returncode != 0:
            errs.append(f"session ended {p.returncode}")
    except OSError as e:
        errs.append(f"the session died: {e}")
    finally:
        guard.cancel()
        _kill_group(p.pid)
        p.wait()
    print(("✅" if not errs else "❌") + f" stage interrupt {name}")
    for e in errs:
        print(f"   -> {e}")
    return 1 if errs else 0


def _interrupt_row(binary, tmp, name, line, has_pid):
    """Ctrl-C in a session, sent to the group as a terminal sends it: the line
    ends, what it ran is gone, and the session goes on with `$?` 130."""
    pid_file = os.path.join(tmp, "pid")
    if os.path.exists(pid_file):
        os.remove(pid_file)
    p = subprocess.Popen([binary, "--shell", "--quiet"], cwd=tmp,
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, start_new_session=True,
                         **TEXT_UTF8)
    errs = []
    guard = threading.Timer(t(60), _kill_group, (p.pid,))
    guard.daemon = True
    guard.start()
    try:
        # A line's reply says the handlers are in.
        p.stdin.write("echo up\n")
        p.stdin.flush()
        _read_to(p.stdout, "up")
        p.stdin.write(line + "\n")
        p.stdin.flush()
        ready, seen = _read_to(p.stdout, "ready")
        if not ready:
            errs.append(f"no ready line: {seen}")
        else:
            os.killpg(p.pid, signal.SIGINT)
            p.stdin.write("echo status=$?\nexit\n")
            p.stdin.close()
            out = _tail_of(p.stdout)
            p.wait()
            if "status=130" not in out:
                errs.append(f"no status=130: {out[-200:]!r}")
            if "never" in out:
                errs.append("the list went on")
            if p.returncode != 0:
                errs.append(f"session ended {p.returncode}")
            if has_pid and not _gone_soon(pid_file):
                errs.append("the program outlived its line")
    except OSError as e:
        errs.append(f"the session died: {e}")
    finally:
        guard.cancel()
        _kill_group(p.pid)
        p.wait()
    print(("✅" if not errs else "❌") + f" interrupt {name}")
    for e in errs:
        print(f"   -> {e}")
    return 1 if errs else 0


def _late_interrupt_row(binary, tmp, delay, name):
    """A Ctrl-C that ended a program reaches the shell late, as under load: it
    ends that line's wait and is not the next line's. The program gets its
    SIGINT alone; the shell's comes @p delay seconds after, with its next line
    (`sleep`, longer than that) already queued, which a shell that did not pair
    the two would cancel. Nothing in the shell waits for it."""
    pid_file = os.path.join(tmp, "pid")
    if os.path.exists(pid_file):
        os.remove(pid_file)
    p = subprocess.Popen([binary, "--shell", "--quiet"], cwd=tmp,
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, start_new_session=True,
                         **TEXT_UTF8)
    errs = []
    guard = threading.Timer(t(60), _kill_group, (p.pid,))
    guard.daemon = True
    guard.start()
    try:
        p.stdin.write("echo up\n")
        p.stdin.flush()
        _read_to(p.stdout, "up")
        p.stdin.write(READY_COMMAND + "; echo never\n")
        p.stdin.flush()
        ready, seen = _read_to(p.stdout, "ready")
        if not ready:
            errs.append(f"no ready line: {seen}")
        else:
            with open(pid_file, encoding="utf-8") as f:
                os.kill(int(f.read().strip()), signal.SIGINT)
            p.stdin.write(f"echo status=$?\nsleep {int(delay) + 2}\nexit\n")
            p.stdin.flush()
            time.sleep(delay)
            os.kill(p.pid, signal.SIGINT)
            p.stdin.close()
            out = _tail_of(p.stdout)
            p.wait()
            if "status=130" not in out:
                errs.append(f"no status=130: {out[-200:]!r}")
            if "never" in out:
                errs.append("the list went on")
            if p.returncode != 0:
                errs.append(f"session ended {p.returncode}")
    except OSError as e:
        errs.append(f"the session died: {e}")
    finally:
        guard.cancel()
        _kill_group(p.pid)
        p.wait()
    print(("✅" if not errs else "❌") + f" interrupt {name}")
    for e in errs:
        print(f"   -> {e}")
    return 1 if errs else 0


def _two_late_interrupts_row(binary, tmp):
    """Two lines in a row, each ended by its program's own SIGINT, and both
    copies of the shell's reach it late, during a third line: neither cancels
    it."""
    pids = [os.path.join(tmp, "pid"), os.path.join(tmp, "pid2")]
    for path in pids:
        if os.path.exists(path):
            os.remove(path)
    p = subprocess.Popen([binary, "--shell", "--quiet"], cwd=tmp,
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, start_new_session=True,
                         **TEXT_UTF8)
    errs = []
    guard = threading.Timer(t(60), _kill_group, (p.pid,))
    guard.daemon = True
    guard.start()
    try:
        p.stdin.write("echo up\n")
        p.stdin.flush()
        _read_to(p.stdout, "up")
        for path in pids:
            name = os.path.basename(path)
            p.stdin.write(READY_COMMAND.replace("> pid;", f"> {name};") + "\n")
            p.stdin.flush()
            ready, seen = _read_to(p.stdout, "ready")
            if not ready:
                errs.append(f"no ready line: {seen}")
                break
            with open(path, encoding="utf-8") as f:
                os.kill(int(f.read().strip()), signal.SIGINT)
        else:
            p.stdin.write("echo status=$?\nsleep 3\nexit\n")
            p.stdin.flush()
            time.sleep(0.5)
            os.kill(p.pid, signal.SIGINT)
            time.sleep(0.1)
            os.kill(p.pid, signal.SIGINT)
            p.stdin.close()
            out = _tail_of(p.stdout)
            p.wait()
            if "status=130" not in out:
                errs.append(f"no status=130: {out[-200:]!r}")
            if p.returncode != 0:
                errs.append(f"session ended {p.returncode}")
    except OSError as e:
        errs.append(f"the session died: {e}")
    finally:
        guard.cancel()
        _kill_group(p.pid)
        p.wait()
    print(("✅" if not errs else "❌") + " interrupt two_late_signals")
    for e in errs:
        print(f"   -> {e}")
    return 1 if errs else 0


# A program `dbg continue` waits on: it says so, then sleeps past the row's
# guard, so only the Ctrl-C ends it.
WAITING_DEBUGGEE = (
    '"""Sleeps, then says so."""\nimport time\n\n'
    "task main() -> int:\n"
    '    """Waits."""\n'
    '    print("asleep")\n'
    "    time.sleep(300000ms)\n"
    '    print("woke")\n'
    "    return 0\n"
)


def _table_row_interrupt_row(binary, tmp):
    """Ctrl-C on a line that is one row of the command table, with no operator
    and no `$`: it ends with `$?` 130 and the session goes on. `dbg continue`
    holds the line while the program runs, its output streaming (so `asleep`
    is the event the Ctrl-C waits for), and the Ctrl-C ends the program."""
    with open(os.path.join(tmp, "waits.velo"), "w", encoding="utf-8") as f:
        f.write(WAITING_DEBUGGEE)
    p = subprocess.Popen([binary, "--shell", "--quiet"], cwd=tmp,
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, start_new_session=True,
                         **TEXT_UTF8)
    errs = []
    guard = threading.Timer(t(60), _kill_group, (p.pid,))
    guard.daemon = True
    guard.start()
    try:
        p.stdin.write("dbg run waits.velo\n")
        p.stdin.flush()
        _read_to(p.stdout, "dbg: debugging")
        p.stdin.write("dbg continue\n")
        p.stdin.flush()
        asleep, seen = _read_to(p.stdout, "asleep")
        if not asleep:
            errs.append(f"the program's output did not stream: {seen}")
        os.killpg(p.pid, signal.SIGINT)
        p.stdin.write("echo status=$?\nexit\n")
        p.stdin.close()
        out = _tail_of(p.stdout)
        p.wait()
        if "status=130" not in out:
            errs.append(f"no status=130: {out[-300:]!r}")
        if "did not finish" not in out:
            errs.append(f"the program was not ended: {out[-300:]!r}")
        if "overran slice" in out:
            errs.append(f"the line blocked a scheduler: {out[-300:]!r}")
        if p.returncode != 0:
            errs.append(f"session ended {p.returncode}")
    except OSError as e:
        errs.append(f"the session died: {e}")
    finally:
        guard.cancel()
        _kill_group(p.pid)
        p.wait()
    print(("✅" if not errs else "❌") + " interrupt a_table_row")
    for e in errs:
        print(f"   -> {e}")
    return 1 if errs else 0


def _prompt_interrupt_row(binary, tmp):
    """A Ctrl-C at a prompt is nobody's: the next line runs, whole."""
    p = subprocess.Popen([binary, "--shell", "--quiet"], cwd=tmp,
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, start_new_session=True,
                         **TEXT_UTF8)
    errs = []
    guard = threading.Timer(t(60), _kill_group, (p.pid,))
    guard.daemon = True
    guard.start()
    try:
        p.stdin.write("echo up\n")
        p.stdin.flush()
        _read_to(p.stdout, "up")
        # At the prompt, which answers the Ctrl-C with a line of its own.
        if not _read_chars_to(p.stdout, PROMPT):
            errs.append("no prompt")
        os.killpg(p.pid, signal.SIGINT)
        if not _read_chars_to(p.stdout, "\n"):
            errs.append("no answer to the Ctrl-C")
        p.stdin.write("sh -c 'sleep 0.3; echo b'; echo c; echo status=$?\n"
                      "exit\n")
        p.stdin.close()
        out = _tail_of(p.stdout)
        p.wait()
        for want in ("b\n", "c\n", "status=0"):
            if want not in out:
                errs.append(f"no {want!r}: {out[-200:]!r}")
    except OSError as e:
        errs.append(f"the session died: {e}")
    finally:
        guard.cancel()
        _kill_group(p.pid)
        p.wait()
    print(("✅" if not errs else "❌") + " interrupt at_a_prompt")
    for e in errs:
        print(f"   -> {e}")
    return 1 if errs else 0


def _read_interrupt_row(binary, tmp, name, line, hold):
    """A Ctrl-C after the REPL read a line cancels it, as bash's does: with
    @p hold the REPL holds the line until the Ctrl-C has come (the read-to-run
    window, VELO_SHELL_TEST_HOLD_LINE), and the line never runs; without, it
    comes once the line said `ready`. Either way `$?` is 130 and the session
    goes on. @p line reads the `quiet` fifo, which never answers."""
    env = dict(os.environ)
    if hold:
        env["VELO_SHELL_TEST_HOLD_LINE"] = line
    p = subprocess.Popen([binary, "--shell", "--quiet"], cwd=tmp, env=env,
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, start_new_session=True,
                         **TEXT_UTF8)
    errs = []
    guard = threading.Timer(t(30), _kill_group, (p.pid,))
    guard.daemon = True
    guard.start()
    try:
        p.stdin.write("echo up\n")
        p.stdin.flush()
        _read_to(p.stdout, "up")
        p.stdin.write(line + "\n")
        p.stdin.flush()
        said, seen = _read_to(p.stdout, "held" if hold else "ready")
        if not said:
            errs.append(f"no {'held' if hold else 'ready'} line: {seen}")
        else:
            os.killpg(p.pid, signal.SIGINT)
            p.stdin.write("echo status=$?\nexit\n")
            p.stdin.close()
            out = _tail_of(p.stdout)
            p.wait()
            if "status=130" not in out:
                errs.append(f"no status=130: {out[-200:]!r}")
            if hold and re.search(r"(^|> )ran$", "".join(seen) + out,
                                  re.M):
                errs.append("the line ran")
            if p.returncode != 0:
                errs.append(f"session ended {p.returncode}")
    except OSError as e:
        errs.append(f"the session died: {e}")
    finally:
        guard.cancel()
        _kill_group(p.pid)
        p.wait()
    print(("✅" if not errs else "❌") + f" interrupt {name}")
    for e in errs:
        print(f"   -> {e}")
    return 1 if errs else 0


def _stop_row(binary, tmp, name, argv, sig, want):
    """A signal to a line or a script with no session: 128 + n, tree gone."""
    pid_file = os.path.join(tmp, "pid")
    if os.path.exists(pid_file):
        os.remove(pid_file)
    p = subprocess.Popen(argv, cwd=tmp, stdin=subprocess.DEVNULL,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         start_new_session=True,
                         preexec_fn=die_with_harness, **TEXT_UTF8)
    errs = []
    guard = threading.Timer(t(60), _kill_group, (p.pid,))
    guard.daemon = True
    guard.start()
    try:
        ready, seen = _read_to(p.stdout, "ready")
        if not ready:
            errs.append(f"no ready line: {seen}")
        else:
            os.killpg(p.pid, sig)
            tail = _tail_of(p.stdout)
            p.wait()
            if p.returncode != want:
                errs.append(f"status {p.returncode}, want {want}")
            if "never" in tail:
                errs.append("a command after the stopped one ran")
            if not _gone_soon(pid_file):
                errs.append("the program outlived the stop")
    finally:
        guard.cancel()
        _kill_group(p.pid)
        p.wait()
    print(("✅" if not errs else "❌") + f" stop {name}")
    for e in errs:
        print(f"   -> {e}")
    return 1 if errs else 0


def _session_130_row(binary, tmp):
    """In a REPL, even one that reads a pipe, a status of 130 from a program
    ends the line, whichever way the Ctrl-C reached it (gitea #943); outside
    one it does not (the line rows)."""
    script = ("sh -c 'exit 130' | cat | wc -l; echo never\necho a=$?\n"
              "for x in 1 2; do sh -c 'exit 130'; echo n; done\necho b=$?\n"
              "sh -c 'exit 130'; echo no\necho c=$?\nexit\n")
    try:
        r = run_capped([binary, "--shell", "--quiet"], input=script, cwd=tmp,
                       timeout=t(30), **TEXT_UTF8)
        errs = []
        shown = [line.replace("velo> ", "").strip()
                 for line in r.stdout.split("\n")]
        for word in ("never", "n", "no"):
            if word in shown:
                errs.append(f"{word!r} ran")
        for want in ("a=130", "b=130", "c=130"):
            if want not in r.stdout:
                errs.append(f"no {want}")
    except subprocess.TimeoutExpired:
        errs = [timeout_note(30)]
    print(("✅" if not errs else "❌") + " session_status_130_ends_the_line")
    for e in errs:
        print(f"   -> {e}")
    return 1 if errs else 0


def _signal_rows(binary, tmp):
    failures = _prompt_interrupt_row(binary, tmp)
    failures += _table_row_interrupt_row(binary, tmp)
    fifo = os.path.join(tmp, "fifo")
    os.mkfifo(fifo)
    feeder = subprocess.Popen(["sh", "-c", "while :; do yes > fifo; done"],
                              cwd=tmp, stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL,
                              start_new_session=True,
                              preexec_fn=die_with_harness)
    try:
        for name, line, has_pid in INTERRUPT_LINES:
            failures += _interrupt_row(binary, tmp, name, line, has_pid)
        failures += _late_interrupt_row(binary, tmp, 0.15, "late_signal")
        failures += _late_interrupt_row(binary, tmp, 1.5, "very_late_signal")
        failures += _two_late_interrupts_row(binary, tmp)
    finally:
        _kill_group(feeder.pid)
        feeder.wait()
    quiet = os.path.join(tmp, "quiet")
    os.mkfifo(quiet)
    holder = os.open(quiet, os.O_RDWR)  # A writer that never writes.
    try:
        _pipe_prepare(tmp)
        for name, line, says_ready, waits in STAGE_INTERRUPT_LINES:
            if not os.path.isdir("/proc"):
                # The rows count the session's threads in /proc.
                print(f"⏭  stage interrupt {name} (no /proc)")
                continue
            failures += _stage_interrupt_row(binary, tmp, name, line,
                                             says_ready, waits)
        failures += _read_interrupt_row(binary, tmp, "after_the_read",
                                        "echo ran; cat quiet", True)
        failures += _read_interrupt_row(binary, tmp, "after_the_start",
                                        "echo ready; cat quiet", False)
    finally:
        os.close(holder)
    cmd = [binary, "--quiet", "--cores", "2", "--shell-cmd", READY_COMMAND]
    script = os.path.join(tmp, "stays.velosh")
    with open(script, "w", encoding="utf-8") as f:
        f.write(READY_COMMAND + "\necho never\n")
    failures += _stop_row(binary, tmp, "line_sigint", cmd, signal.SIGINT, 130)
    failures += _stop_row(binary, tmp, "list_sigint",
                          cmd[:-1] + [READY_COMMAND + "; echo never"],
                          signal.SIGINT, 130)
    failures += _stop_row(binary, tmp, "line_sigterm", cmd, signal.SIGTERM, 143)
    failures += _stop_row(binary, tmp, "script_sigint",
                          [binary, "--quiet", script], signal.SIGINT, 130)
    # A stop after a `dbg` line: a cluster inside the run must not end stops.
    prog = _write_debuggee(tmp)
    after_dbg = os.path.join(tmp, "after_dbg.velosh")
    with open(after_dbg, "w", encoding="utf-8") as f:
        f.write(f"dbg run {prog} > /dev/null\ndbg quit > /dev/null\n"
                "sh -c 'trap \"\" TERM; echo $$ > pid; echo ready 1>&2; "
                "sleep 100'\n")
    failures += _stop_row(binary, tmp, "after_dbg",
                          [binary, "--quiet", after_dbg], signal.SIGTERM, 143)
    return failures


def _rss_bound(binary, vsh, backend, tmp):
    """A row's peak-RSS bound on @p backend: the peak of `echo y` there plus
    PIPE_RSS_GROWTH_KB; None when that baseline run fails."""
    err, base = _pipe_rss_row(_pipe_argv(binary, vsh, backend, "echo y"),
                              "y\n", tmp, t(120))
    return None if err is not None else base + PIPE_RSS_GROWTH_KB


def _peak_kib(usage):
    """ru_maxrss in KiB: macOS reports it in bytes, Linux in KiB."""
    if sys.platform == "darwin":
        return usage.ru_maxrss // 1024
    return usage.ru_maxrss


def _pipe_rss_row(argv, want, cwd, timeout):
    """The child's stdout, status and peak RSS, read from wait4. The output goes
    to a file: a pipe here would be this harness's buffer, not the shell's."""
    out_path = os.path.join(cwd, "rss.out")
    with open(out_path, "wb") as out, open(os.devnull, "rb") as null:
        p = subprocess.Popen(argv, stdin=null, stdout=out, cwd=cwd)
        deadline = time.monotonic() + timeout
        while True:
            pid, st, usage = os.wait4(p.pid, os.WNOHANG)
            if pid != 0:
                break
            if time.monotonic() > deadline:
                p.kill()
                os.wait4(p.pid, 0)
                return "timed out", 0
            time.sleep(0.01)
        p.returncode = os.waitstatus_to_exitcode(st)
    with open(out_path, "r", encoding="utf-8") as f:
        got = f.read(1 << 20)
    if p.returncode != 0 or got != want:
        return f"status {p.returncode}, stdout {got[:80]!r}", _peak_kib(usage)
    return None, _peak_kib(usage)


LINES_PROGRAM = ('"""Every line reader on a CRLF file."""\n\n'
                 'task main() -> int ! IoError:\n'
                 '    """Prints each line length, three ways."""\n'
                 '    f = open("crlf.txt") !\n    print(len(readline(f)) - 1)\n'
                 '    close(f)\n    g = open("crlf.txt") !\n'
                 '    for line in g:\n        print(len(line))\n'
                 '    close(g)\n    h = open("crlf.txt") !\n'
                 '    for l in lines(h):\n        print(len(l))\n'
                 '    close(h)\n    return 0\n')


# The bytes, not text: universal newlines would hide a CR CR LF.
NEWLINES_PROGRAM = ('"""print is text, write is bytes."""\n\n'
                    'task main() -> int ! IoError:\n'
                    '    """Both, to stdout and to a file."""\n'
                    '    print("a")\n    print("b\\nc")\n'
                    '    write(stdout(), "x\\ny\\r\\n")\n'
                    '    f = open("nl.txt", "w") !\n'
                    '    print("p", file=f)\n    write(f, "w\\n")\n'
                    '    close(f)\n    return 0\n')
NEWLINES_STDOUT = b"a\r\nb\r\nc\r\nx\ny\r\n"
FAULT_PROGRAM = ('"""A fault line is text."""\n\n'
                 'task main() -> int:\n    """Indexes past the end."""\n'
                 '    xs: List[int] = []\n    print(xs[3])\n    return 0\n')


# The POSIX shell rows are one run_tests.py group per family, so the ctest
# rung runs them side by side (tests/system/CMakeLists.txt reads the group
# names from run_tests.py's table): `shell_pipes` (the pipeline table on the
# native backend, then the script, sh, strict, glob and device rows),
# `shell_pipes_vm_a|b|c|d|e` (the pipeline table on the VM, a fifth each: a VM
# row pays the vsh image's start), `shell_sessions` (jobs, sessions, signals,
# kill) and `shell_rss` (the peak-RSS rows). On Windows `shell_pipes` runs the
# Windows rows and the others have none.
VM_PIPE_PARTS = {"a": 0, "b": 1, "c": 2, "d": 3, "e": 4}


def _part(rows, k, n):
    """Part k (from 0) of @p n in-order parts of @p rows."""
    return rows[len(rows) * k // n:len(rows) * (k + 1) // n]


# Rows that read /proc to find a pid, skipped where there is none.
PIPE_ROWS_NEED_PROC = {"kill_a_pid", "kill_a_pid_probe_and_kill"}


def _pipe_rows(binary, vsh, tmp, backends, rows):
    """The pipeline table @p rows on @p backends. Failed rows' count."""
    failures = 0
    if not os.path.exists("/proc/self/stat"):
        for name in sorted(PIPE_ROWS_NEED_PROC & {r[0] for r in rows}):
            print(f"⏭  {name} (no /proc)")
        rows = [r for r in rows if r[0] not in PIPE_ROWS_NEED_PROC]
    print(f"\n🐚 Running {len(rows)} shell pipeline rows on "
          f"{' and '.join(backends)}.\n")
    for backend in backends:
        for name, line, want_out, want_status, files in rows:
            _pipe_prepare(tmp)
            errs = []
            try:
                r = run_capped(_pipe_argv(binary, vsh, backend, line),
                               input="", cwd=tmp, env=_pipe_env(),
                               timeout=t(30), **TEXT_UTF8)
            except subprocess.TimeoutExpired:
                print(f"❌ {backend} {name} ({timeout_note(30)})")
                failures += 1
                continue
            if r.returncode != want_status:
                errs.append(f"status {r.returncode}, want {want_status}")
            if want_out is not None and r.stdout != want_out:
                errs.append(f"stdout {r.stdout!r}, want {want_out!r}")
            for path, text in (files or {}).items():
                full = os.path.join(tmp, path)
                got = None
                if os.path.exists(full):
                    with open(full, encoding="utf-8") as f:
                        got = f.read()
                if got != text:
                    errs.append(f"{path} holds {got!r}, want {text!r}")
            print(("✅" if not errs else "❌") + f" {backend} {name}")
            if errs:
                failures += 1
                for e in errs:
                    print(f"   -> {e}")
                print(f"   --- stderr ---\n{r.stderr.strip()[-400:]}")
    return failures


def _session_lines_row(binary, tmp):
    """A session's lines finish whole, and a faulted line is the next one's
    `$?`. Failed rows' count."""
    failures = 0
    # A line finishes before the next is read, and its output is whole; its
    # diagnostics are the session's stderr.
    script = ("echo hi | wc -l\nnosuchcommand\n"
              "yes | head -n 20000 | tail -n 1\n"
              "yes | head -n 20000\nversion\n"
              "echo x > f\ncat f\necho \x01kept\necho \x02kept\nexit\n")
    _pipe_prepare(tmp)
    try:
        r = run_capped([binary, "--shell", "--quiet"], input=script, cwd=tmp,
                       timeout=t(60), **TEXT_UTF8)
        errs = []
        if r.returncode != 0:
            errs.append(f"status {r.returncode}")
        if r.stdout.count("y\n") != 20001:
            errs.append(f"{r.stdout.count(chr(121) + chr(10))} y lines")
        pos = 0
        if "velo: nosuchcommand: command not found" not in r.stderr:
            errs.append(f"no diagnostic on stderr: {r.stderr[-200:]!r}")
        for want in (r"^(?:velo> )*1$",
                     r"Velo version \d", r"^(?:velo> )*x$",
                     "^(?:velo> )*\x01kept$", "^(?:velo> )*\x02kept$"):
            m = re.compile(want, re.MULTILINE).search(r.stdout, pos)
            if m is None:
                errs.append(f"missing or out of order: /{want}/")
            else:
                pos = m.end()
        prompts = r.stdout.count("velo> ")
        if prompts != 10:
            errs.append(f"{prompts} prompts, want 10: a part of a line prompted")
    except subprocess.TimeoutExpired:
        errs = [timeout_note(60)]
    # A line that faults is no success: here `pipe()` runs out of descriptors.
    many = " | ".join(["cat"] * 12)
    r = run_capped(["/bin/sh", "-c",
                    f'ulimit -n 24; exec "{binary}" --quiet --cores 2 '
                    f"--shell-cmd '{many}'"],
                   input="", cwd=tmp, timeout=t(30), **TEXT_UTF8)
    if r.returncode == 0:
        errs.append("a line that faulted reported 0")
    # In a session it is the next line's `$?`.
    many = " | ".join(["cat"] * 30)
    with open(os.path.join(tmp, "faults.in"), "w", encoding="utf-8") as f:
        f.write(f"false\n{many}\necho status=$?\nexit\n")
    r = run_capped(["/bin/sh", "-c", f'ulimit -n 32; exec "{binary}" --quiet '
                    "--shell < faults.in"],
                   input="", cwd=tmp, timeout=t(30), **TEXT_UTF8)
    if "status=126" not in r.stdout:
        errs.append(f"a faulted line's status: {r.stdout[-200:]!r}")
    print(("✅" if not errs else "❌") + " session_lines")
    if errs:
        failures += 1
        for e in errs:
            print(f"   -> {e}")
    return failures


def _rss_rows(binary, vsh, tmp):
    """The peak-RSS rows: pipelines, then scripts. Failed rows' count."""
    failures = 0
    bounds = {b: _rss_bound(binary, vsh, b, tmp) for b in shell_backends()}
    with open(os.path.join(tmp, "big.txt"), "w", encoding="utf-8") as f:
        for _ in range(800):  # In chunks: wait4's floor is this runner's peak.
            f.write("0123456789\n" * 10000)
    for backend in shell_backends():
        for name, line, want in PIPE_RSS_CASES:
            err, rss = _pipe_rss_row(_pipe_argv(binary, vsh, backend, line),
                                     want, tmp, t(120))
            bound = bounds[backend]
            if err is None and bound is None:
                err = "no baseline: `echo y` failed"
            elif err is None and rss > bound:
                err = f"peak RSS {rss} KiB, bound {bound}"
            print(("✅" if err is None else "❌")
                  + f" {backend} {name} (peak RSS {rss} KiB)")
            if err is not None:
                failures += 1
                print(f"   -> {err}")

    for backend in shell_backends():
        for name, text, want in SCRIPT_RSS_CASES:
            path = os.path.join(tmp, "rss.velosh")
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)
            err, rss = _pipe_rss_row(_script_argv(binary, vsh, backend, path),
                                     want, tmp, t(120))
            bound = bounds[backend]
            if err is None and bound is None:
                err = "no baseline: `echo y` failed"
            elif err is None and rss > bound:
                err = f"peak RSS {rss} KiB, bound {bound}"
            print(("✅" if err is None else "❌")
                  + f" {backend} script {name} (peak RSS {rss} KiB)")
            if err is not None:
                failures += 1
                print(f"   -> {err}")
    return failures


def _pipes_part(binary, vsh, tmp):
    """The native pipeline table and the file-driven script families."""
    failures = _pipe_rows(binary, vsh, tmp, ("native",), PIPE_TEST_CASES)
    failures += _script_rows(binary, vsh, tmp)
    failures += _sh_rows(binary, vsh, tmp)
    failures += _strict_rows(binary, vsh, tmp)
    failures += _vm_cores_row(binary, vsh, tmp)
    failures += _glob_root_row(binary, vsh, tmp)
    failures += _device_root_row(binary, vsh, tmp)
    return failures


def _sessions_part(binary, vsh, tmp):
    """Jobs, sessions, signals and kill."""
    failures = _jobs_leak_row(binary, tmp)
    failures += _session_row(binary, tmp)
    failures += _session_vars_row(binary, tmp)
    failures += _session_prompt_row(binary, tmp)
    failures += _session_open_cap_row(binary, tmp)
    failures += _session_jobs_row(binary, tmp)
    failures += _session_130_row(binary, tmp)
    failures += _signal_rows(binary, tmp)
    failures += _quiet_rows(binary, tmp)
    failures += _kill_rows(binary, tmp)
    failures += _session_lines_row(binary, tmp)
    return failures


def _run_part(binary_path, part, posix_part):
    """One group's rows: @p posix_part(binary, vsh, tmp) -> failed rows, run in
    a temp dir that is removed; Windows has rows only for `pipes`."""
    binary = str(Path(binary_path).resolve())
    vsh = str(Path(__file__).resolve().parents[3] / "modules/shell/vsh.velo")
    if common.TARGET_WINDOWS:
        if part == "pipes":
            from .shell_windows import _run_windows_pipe_tests
            return _run_windows_pipe_tests(binary, vsh)
        print("no Windows rows in this group")
        return 0
    tmp = common.mkdtemp()
    try:
        return 0 if posix_part(binary, vsh, tmp) == 0 else 1
    finally:
        common.rmtemp(tmp)


def run_shell_pipe_tests(binary_path):
    """Pipes and redirects in the velo shell on the native backend and the
    script families; on Windows the rows that can run there."""
    return _run_part(binary_path, "pipes", _pipes_part)


def run_shell_pipes_vm_tests(binary_path, which):
    """The pipeline table on the VM: part @p which (`a` to `e`)."""
    if "vm" not in shell_backends():
        print("no VM shell without libffi: the group skips")
        return 0
    part = _part(PIPE_TEST_CASES, VM_PIPE_PARTS[which], len(VM_PIPE_PARTS))
    return _run_part(
        binary_path, "vm",
        lambda binary, vsh, tmp: _pipe_rows(binary, vsh, tmp, ("vm",), part))


def run_shell_sessions_tests(binary_path):
    """Jobs, sessions, signals and kill, through the `--shell` REPL."""
    return _run_part(binary_path, "sessions", _sessions_part)


def run_shell_rss_tests(binary_path):
    """Peak RSS of streaming pipelines and long scripts on both backends."""
    return _run_part(binary_path, "rss", _rss_rows)
