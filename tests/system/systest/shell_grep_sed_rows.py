# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""The grep and sed rows of the shell's pipeline table: GREP_SED_CASES, spliced
into systest/shell.py's PIPE_TEST_CASES at the place they were written. Moved
verbatim; same row shape as there: (name, line, expected stdout or None,
status, {file: expected text})."""

GREP_SED_CASES = [
    # gitea #333: grep, written in velo; the options are POSIX's.
    ("grep_basic", "grep b in.txt", "b\n", 0, {}),
    ("grep_invert", "grep -v b in.txt", "a\nc\n", 0, {}),
    ("grep_count_invert", "grep -c -v b in.txt", "2\n", 0, {}),
    ("grep_number", "grep -n c in.txt", "3:c\n", 0, {}),
    ("grep_no_match_is_1", "grep zzz in.txt", "", 1, {}),
    ("grep_quiet_match", "grep -q a in.txt; echo $?", "0\n", 0, {}),
    ("grep_ere", "grep -E 'a|c' in.txt", "a\nc\n", 0, {}),
    ("grep_bre_plus_is_literal", "printf 'a+b\\naab\\n' | grep 'a+b'",
     "a+b\n", 0, {}),
    ("grep_bre_escaped_plus", "printf 'a+b\\naab\\n' | grep 'a\\+b'",
     "aab\n", 0, {}),
    ("grep_ignore_case_stdin", "printf 'A\\nB\\n' | grep -i b", "B\n", 0, {}),
    ("grep_two_files_prefix", "grep a in.txt in.txt", "in.txt:a\nin.txt:a\n",
     0, {}),
    ("grep_files_with_matches", "grep -l a in.txt; grep -l z in.txt", "in.txt\n",
     1, {}),
    ("grep_fixed", "printf 'a.b\\naxb\\n' | grep -F a.b", "a.b\n", 0, {}),
    ("grep_line_regexp", "printf 'ab\\nb\\n' | grep -x b", "b\n", 0, {}),
    ("grep_two_e", "grep -e a -e c in.txt", "a\nc\n", 0, {}),
    ("grep_patterns_file", "printf 'a\\nc\\n' > grepf; grep -f grepf in.txt",
     "a\nc\n", 0, None),
    ("grep_missing_file", "grep -s a nosuchfile", "", 2, {}),
    ("grep_bad_pattern_is_2", "grep -E '(' in.txt; echo $?", "2\n", 0, {}),
    ("grep_unbalanced_close_is_2", "grep -E 'a)(b' in.txt 2>/dev/null; echo $?",
     "2\n", 0, {}),
    ("grep_backref_is_refused", "grep '\\(a\\)\\1' in.txt; echo $?", "2\n", 0,
     {}),
    ("grep_f_missing_is_2", "grep -f nosuchpats a in.txt; echo $?", "2\n", 0,
     {}),
    ("grep_c_two_files", "grep -c a in.txt in.txt", "in.txt:1\nin.txt:1\n", 0,
     {}),
    ("grep_l_beats_c", "grep -c -l a in.txt", "in.txt\n", 0, {}),
    ("grep_double_dash", "printf '%s\\n' -in | grep -- -in", "-in\n", 0, {}),
    ("grep_directory_is_2", "mkdir -p grepdir 2>/dev/null; grep a grepdir; "
     "echo $?", "2\n", 0, None),
    # A directory operand: `is a directory` on stderr, status 2.
    ("wc_directory_is_2", "mkdir -p dd 2>/dev/null; wc dd 2>/dev/null; echo $?",
     "2\n", 0, None),
    ("head_directory_is_2", "mkdir -p dd 2>/dev/null; head dd 2>/dev/null; "
     "echo $?", "2\n", 0, None),
    ("tail_directory_is_2", "mkdir -p dd 2>/dev/null; tail dd 2>/dev/null; "
     "echo $?", "2\n", 0, None),
    ("grep_errors_are_stderr", "grep a nosuchfile in.txt 2>/dev/null",
     "in.txt:a\n", 2, {}),
    # gitea #1929: a match that spends its step budget (20000 optional `a`s
    # expand 40000 instructions at every byte) is grep's error, status 2.
    ("grep_step_budget_is_2", "printf '%s\\n' " + "a" * 2000
     + " | grep -E '(?:a?){20000}c' 2>&1; echo $?",
     "grep: step budget exhausted (33570432 steps)\n2\n", 0, {}),
    # gitea #334: sed, written in velo; the expectations are /usr/bin/sed's, but
    # a directory is 2 (as grep's), and line 0, an empty pattern with no
    # pattern before it and a back-reference in a pattern are refused (status 1).
    ("sed_print_line", "sed -n 2p in.txt", "b\n", 0, {}),
    ("sed_delete_line", "sed 2d in.txt", "a\nc\n", 0, {}),
    ("sed_delete_range", "sed '2,3d' in.txt", "a\n", 0, {}),
    ("sed_last_line", "sed -n '$p' in.txt", "c\n", 0, {}),
    ("sed_last_of_two_files", "sed -n '$p' in.txt in.txt", "c\n", 0, {}),
    ("sed_regex_address", "sed -n '/b/p' in.txt", "b\n", 0, {}),
    ("sed_regex_range", "sed -n '/a/,/b/p' in.txt", "a\nb\n", 0, {}),
    ("sed_negated", "sed '2!d' in.txt", "b\n", 0, {}),
    ("sed_subst_first", "printf 'aaa\\n' | sed 's/a/X/'", "Xaa\n", 0, {}),
    ("sed_subst_global", "printf 'aaa\\n' | sed 's/a/X/g'", "XXX\n", 0, {}),
    ("sed_subst_global_caret", "printf 'aaa\\n' | sed 's/^a/X/g'", "Xaa\n",
     0, {}),
    ("sed_subst_empty_matches", "printf 'abc\\n' | sed 's/b*/X/g'",
     "XaXcX\n", 0, {}),
    ("sed_subst_ampersand", "printf 'foo\\n' | sed 's/o/[&]/g'",
     "f[o][o]\n", 0, {}),
    ("sed_subst_escaped_ampersand", "printf 'foo\\n' | sed 's/o/\\&/'",
     "f&o\n", 0, {}),
    ("sed_subst_groups", "printf 'ab\\n' | sed 's/\\(a\\)\\(b\\)/\\2\\1/'",
     "ba\n", 0, {}),
    ("sed_subst_other_delimiter", "printf 'a/b\\n' | sed 's|/|-|'", "a-b\n",
     0, {}),
    ("sed_subst_p_flag", "printf 'a\\nb\\n' | sed -n 's/a/X/p'", "X\n", 0, {}),
    ("sed_subst_newline", "printf 'ab\\n' | sed 's/a/&\\n/'", "a\nb\n", 0, {}),
    ("sed_bre_plus", "printf 'aab\\n' | sed 's/a\\+/X/'", "Xb\n", 0, {}),
    ("sed_ere", "printf 'aab\\n' | sed -E 's/(a|b)+/X/'", "X\n", 0, {}),
    ("sed_two_e", "sed -n -e 1p -e 3p in.txt", "a\nc\n", 0, {}),
    ("sed_grouped_ne", "sed -ne 2p in.txt", "b\n", 0, {}),
    ("sed_semicolons", "sed -n '1p;3p' in.txt", "a\nc\n", 0, {}),
    ("sed_script_file", "printf '2d\\n' > sedf; sed -f sedf in.txt",
     "a\nc\n", 0, None),
    ("sed_quit", "sed 2q in.txt", "a\nb\n", 0, {}),
    ("sed_quit_status", "sed 2q5 in.txt; echo $?", "a\nb\n5\n", 0, {}),
    ("sed_stdin", "cat in.txt | sed -n 3p", "c\n", 0, {}),
    ("sed_missing_file", "sed p nosuchfile 2>/dev/null; echo $?", "2\n", 0, {}),
    ("sed_bad_command_is_1", "sed k in.txt 2>/dev/null; echo $?", "1\n", 0, {}),
    ("sed_unbalanced_close_is_1",
     "sed -E 's/a)(b/x/' in.txt 2>/dev/null; echo $?", "1\n", 0, {}),
    ("sed_unterminated_s_is_1", "sed 's/a/b' in.txt 2>/dev/null; echo $?",
     "1\n", 0, {}),
    ("sed_step_budget_is_1", "printf '%s\\n' " + "a" * 2000
     + " | sed -E 's/(?:a?){20000}c/x/' 2>&1; echo $?",
     "sed: step budget exhausted (33682432 steps)\n1\n", 0, {}),
    # A budget per LINE, not per match: `a(.*z)?` reads to the end of the
    # line at every `a`, so 40000 of them were quadratic (about a minute)
    # under the per-match budget; the line's one budget (2^25 + 64 a byte)
    # ends it with the error in well under the row's clock.
    ("sed_global_line_budget_is_1", "printf '%s\\n' " + "a" * 40000
     + " | sed -E 's/a(.*z)?/x/g' 2>&1; echo $?",
     "sed: step budget exhausted (36114432 steps)\n1\n", 0, {}),
    ("sed_subst_group_caret_global", "printf 'aaa\\n' | sed 's/\\(^a\\)/X/g'",
     "Xaa\n", 0, {}),
    ("sed_bre_bar_is_literal", "printf 'a|a|\\n' | sed 's/^a|/X/g'", "Xa|\n",
     0, {}),
    ("sed_word_boundary_after_match", "printf 'aab a\\n' | sed 's/\\ba/X/g'",
     "Xab X\n", 0, {}),
    ("sed_comment_after_command", "sed -n '2p # show' in.txt", "b\n", 0, {}),
    ("sed_q_with_missing_input_is_2", "sed q nosuchfile in.txt 2>/dev/null; "
     "echo $?", "a\n2\n", 0, {}),
    ("sed_line_zero_is_1", "sed 0,/b/d in.txt 2>/dev/null; echo $?", "1\n", 0,
     {}),
    # An empty pattern is the last one run; \cREc is an address, c any byte.
    ("sed_empty_pattern_reuses_address", "sed '/b/s//X/' in.txt",
     "a\nX\nc\n", 0, {}),
    ("sed_empty_pattern_as_address", "sed -n '/b/,//p' in.txt", "b\nc\n", 0,
     {}),
    ("sed_custom_address_delimiter", "sed -n '\\,b,p' in.txt", "b\n", 0, {}),
    ("sed_custom_address_delimiter_escaped", "printf 'a,b\\nc\\n' | "
     "sed -n '\\,a\\,b,p'", "a,b\n", 0, {}),
    ("grep_bracket_keeps_backslash_and_paren",
     "printf 'a(b\\nab\\na\\\\b\\n' | grep -c '[\\(]'", "2\n", 0, {}),
    ("grep_word_edges", "printf 'a foo b\\nafoob\\n' | grep '\\<foo\\>'",
     "a foo b\n", 0, {}),
    ("grep_leading_star_is_literal", "printf '*a\\nb\\n' | grep '*a'", "*a\n",
     0, {}),
    ("sed_empty_pattern_not_run_yet_is_1",
     "sed '2,3s/a/b/;s//X/' in.txt 2>&1; echo $?",
     "sed: no previous regular expression\n1\n", 0, {}),
    ("sed_empty_pattern_group_reference_is_1",
     "sed '/b/s//\\1/' in.txt 2>/dev/null; echo $?", "a\n1\n", 0, {}),
    ("sed_empty_pattern_is_1", "sed 's//x/' in.txt 2>/dev/null; echo $?",
     "1\n", 0, {}),
    ("sed_bad_group_reference_is_1", "sed 's/a/\\1/' in.txt 2>/dev/null; "
     "echo $?", "1\n", 0, {}),
    ("sed_ere_backreference_is_1", "sed -E 's/(a)\\1/x/' in.txt 2>/dev/null; "
     "echo $?", "1\n", 0, {}),
    ("sed_q_takes_one_address_is_1", "sed 1,2q in.txt 2>/dev/null; echo $?",
     "1\n", 0, {}),
    ("sed_directory_is_2", "mkdir -p seddir 2>/dev/null; sed p seddir "
     "2>/dev/null; echo $?", "2\n", 0, None),
]
