/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_cli.c
 * @brief Unit tests for CLI configuration, focused on environment variables.
 *
 * Verifies the precedence chain defaults < environment < command line: an
 * option's value is read from VELO_<UPPER_LONG_OPT> ('-' mapped to '_') over
 * the spec default, and a conflicting command-line argument overrides the
 * environment. Boolean env values are parsed for truthiness.
 *
 * The implementation is included directly so cli_parse drives real parsing.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/cli.c"

#include "test_helpers.h"
#include "unity.h"

/* ========================================================================== */
/* Helpers                                                                    */
/* ========================================================================== */

/* Remove every VELO_ variable this suite touches so tests stay independent. */
static void
clear_velo_env(void)
{
    unsetenv("VELO_VERBOSE");
    unsetenv("VELO_QUIET");
    unsetenv("VELO_LOG_LEVEL");
    unsetenv("VELO_LOG_FILE");
    unsetenv("VELO_CORES");
    unsetenv("VELO_SYSLOG");
    unsetenv("VELO_STDERR_TO_SYSLOG");
    unsetenv("VELO_PARAM");
}

/* Parse from an argv built around a dummy program name.
 *
 * Deliberately NOT wrapped in a `do { ... } while (0)`: config.prog_argv
 * aliases directly into this argv array (correct behavior for cli_parse --
 * it mirrors how a real process's argv outlives main()), so a test that
 * reads config.prog_argv[] after PARSE needs the array to still be on the
 * stack at that point. A do/while block would scope argv to the macro's own
 * braces and the array would go dead the moment PARSE's statement ends --
 * caught as a stack-use-after-scope under ASan. Declaring argv/argc directly
 * in the caller's (the test function's) scope keeps them alive for the rest
 * of the function. Every call site invokes PARSE exactly once, so the
 * unguarded declarations never collide with a second use in the same
 * function -- if that ever changes, give the second call its own scope. */
#define PARSE(config, ...)                                                     \
    char *argv[] = {"velo", __VA_ARGS__};                                      \
    int argc = (int)(sizeof(argv) / sizeof(argv[0]));                          \
    cli_parse((config), argc, argv)

void
setUp(void)
{
    clear_velo_env();
}

void
tearDown(void)
{
    clear_velo_env();
}

/* ========================================================================== */
/* Defaults                                                                   */
/* ========================================================================== */

void
test_defaults_apply_with_no_env_no_args(void)
{
    CliConfig config;
    char *argv[] = {"velo"};

    cli_parse(&config, 1, argv);

    TEST_ASSERT_EQUAL_INT(4, config.num_cores);
    TEST_ASSERT_EQUAL_STRING("warning", config.log_level);
    TEST_ASSERT_FALSE(config.verbose);
    TEST_ASSERT_FALSE(config.syslog);
    TEST_ASSERT_FALSE(config.stderr_to_syslog);
}

void
test_every_option_has_a_generated_given_flag(void)
{
    CliConfig config;
    char *none[] = {"velo"};
    cli_parse(&config, 1, none);
    TEST_ASSERT_FALSE(config.plugin_dir_given);
    TEST_ASSERT_FALSE(config.verbose_given);
    TEST_ASSERT_FALSE(config.num_cores_given);

    char *set[] = {"velo", "--plugin-dir", "d", "--verbose", "--cores", "3"};
    cli_parse(&config, 6, set);
    TEST_ASSERT_TRUE(config.plugin_dir_given);
    TEST_ASSERT_TRUE(config.verbose_given);
    TEST_ASSERT_TRUE(config.num_cores_given);

    /* A malformed integer stores nothing, so it is not given. */
    char *bad[] = {"velo", "--cores", "abc"};
    cli_parse(&config, 3, bad);
    TEST_ASSERT_FALSE(config.num_cores_given);
}

void
test_log_level_given_tells_a_set_level_from_the_default(void)
{
    CliConfig config;
    char *none[] = {"velo"};
    cli_parse(&config, 1, none);
    TEST_ASSERT_FALSE(config.log_level_given);

    /* The default's own spelling, asked for, still counts as given. */
    char *flag[] = {"velo", "--log-level", "warning"};
    cli_parse(&config, 3, flag);
    TEST_ASSERT_TRUE(config.log_level_given);

    setenv("VELO_LOG_LEVEL", "warning", 1);
    cli_parse(&config, 1, none);
    TEST_ASSERT_TRUE(config.log_level_given);
}

/* ========================================================================== */
/* Environment overrides defaults                                            */
/* ========================================================================== */

void
test_env_sets_string_option(void)
{
    CliConfig config;
    char *argv[] = {"velo"};

    setenv("VELO_LOG_LEVEL", "debug", 1);
    cli_parse(&config, 1, argv);

    TEST_ASSERT_EQUAL_STRING("debug", config.log_level);
}

void
test_env_sets_int_option(void)
{
    CliConfig config;
    char *argv[] = {"velo"};

    setenv("VELO_CORES", "16", 1);
    cli_parse(&config, 1, argv);

    TEST_ASSERT_EQUAL_INT(16, config.num_cores);
}

void
test_env_invalid_int_keeps_default(void)
{
    CliConfig config;
    char *argv[] = {"velo"};

    /* A non-numeric value must not clobber the spec default with 0. */
    setenv("VELO_CORES", "notanumber", 1);
    cli_parse(&config, 1, argv);

    TEST_ASSERT_EQUAL_INT(4, config.num_cores);
}

void
test_env_name_maps_hyphen_to_underscore(void)
{
    CliConfig config;
    char *argv[] = {"velo"};

    /* "log-file" must resolve to VELO_LOG_FILE, not VELO_LOG-FILE. */
    setenv("VELO_LOG_FILE", "/tmp/velo.log", 1);
    cli_parse(&config, 1, argv);

    TEST_ASSERT_EQUAL_STRING("/tmp/velo.log", config.log_file);
}

/* ========================================================================== */
/* Boolean env truthiness                                                    */
/* ========================================================================== */

void
test_env_bool_truthy_values_enable_flag(void)
{
    const char *truthy[] = {"1", "true", "TRUE", "yes", "on"};

    for (size_t i = 0; i < sizeof(truthy) / sizeof(truthy[0]); i++) {
        CliConfig config;
        char *argv[] = {"velo"};

        setenv("VELO_VERBOSE", truthy[i], 1);
        cli_parse(&config, 1, argv);
        TEST_ASSERT_TRUE_MESSAGE(config.verbose, truthy[i]);
    }
}

void
test_env_bool_non_truthy_value_leaves_flag_false(void)
{
    CliConfig config;
    char *argv[] = {"velo"};

    setenv("VELO_VERBOSE", "off", 1);
    cli_parse(&config, 1, argv);

    TEST_ASSERT_FALSE(config.verbose);
}

/* ========================================================================== */
/* Command line overrides environment                                        */
/* ========================================================================== */

void
test_cli_arg_overrides_env_separate_value(void)
{
    CliConfig config;

    setenv("VELO_CORES", "2", 1);
    PARSE(&config, "--cores", "8");

    TEST_ASSERT_EQUAL_INT(8, config.num_cores);
}

void
test_cli_arg_overrides_env_inline_value(void)
{
    CliConfig config;

    setenv("VELO_LOG_LEVEL", "warning", 1);
    PARSE(&config, "--log-level=error");

    TEST_ASSERT_EQUAL_STRING("error", config.log_level);
}

void
test_cli_flag_overrides_env_false(void)
{
    CliConfig config;

    setenv("VELO_VERBOSE", "0", 1);
    PARSE(&config, "--verbose");

    TEST_ASSERT_TRUE(config.verbose);
}

/* ========================================================================== */
/* Robustness                                                                 */
/* ========================================================================== */

void
test_log_level_missing_value_does_not_crash(void)
{
    /* A trailing --log-level with no following token must be tolerated rather
     * than read past the end of argv. */
    CliConfig config;
    PARSE(&config, "--log-level");
    TEST_PASS();
}

/* ========================================================================== */
/* Validation (the spec `valid` column)                                       */
/* ========================================================================== */

void
test_valid_value_parses_ok(void)
{
    CliConfig config;
    char *argv[] = {"velo", "--cores", "8"};

    TEST_ASSERT_TRUE(cli_parse(&config, 3, argv));
    TEST_ASSERT_EQUAL_INT(8, config.num_cores);
}

void
test_cpu_affinity_defaults_off_and_takes_the_policies(void)
{
    unsetenv("VELO_CPU_AFFINITY");
    CliConfig config;
    cli_init_defaults(&config);
    TEST_ASSERT_EQUAL_STRING("off", config.cpu_affinity);
    PARSE(&config, "--cpu-affinity", "spread");
    TEST_ASSERT_EQUAL_STRING("spread", config.cpu_affinity);

    setenv("VELO_CPU_AFFINITY", "compact", 1);
    CliConfig env;
    cli_init_defaults(&env);
    char *bare[] = {"velo"};
    TEST_ASSERT_TRUE(cli_parse(&env, 1, bare));
    TEST_ASSERT_EQUAL_STRING("compact", env.cpu_affinity);

    /* `VAR=` is how one unsets a variable, here as for VELO_CORES. */
    setenv("VELO_CPU_AFFINITY", "", 1);
    CliConfig empty;
    cli_init_defaults(&empty);
    TEST_ASSERT_TRUE(cli_parse(&empty, 1, bare));
    unsetenv("VELO_CPU_AFFINITY");
}

void
test_cpu_affinity_refuses_an_unknown_policy(void)
{
    CliConfig config;
    cli_init_defaults(&config);
    char *argv[] = {"velo", "--cpu-affinity", "sideways"};
    TEST_ASSERT_FALSE(cli_parse(&config, 3, argv));
}

void
test_cpu_affinity_takes_a_cpu_list_and_refuses_a_bad_one(void)
{
    unsetenv("VELO_CPU_AFFINITY");
    CliConfig config;
    cli_init_defaults(&config);
    PARSE(&config, "--cpu-affinity", "0-3,8");
    TEST_ASSERT_EQUAL_STRING("0-3,8", config.cpu_affinity);
    static const char *const bad[] = {"5,5", "8-5", "5, 6", "5,", "1024"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CliConfig c;
        cli_init_defaults(&c);
        char *argv[] = {"velo", "--cpu-affinity", (char *)bad[i]};
        TEST_ASSERT_FALSE_MESSAGE(cli_parse(&c, 3, argv), bad[i]);
    }
}

void
test_cores_at_bounds_accepted(void)
{
    CliConfig lo;
    CliConfig hi;
    char buf[8];
    char *lo_argv[] = {"velo", "--cores", "1"};
    char *hi_argv[] = {"velo", "--cores", buf};

    snprintf(buf, sizeof(buf), "%d", VELO_CONFIG_MAX_SCHEDULERS);

    TEST_ASSERT_TRUE(cli_parse(&lo, 3, lo_argv));
    TEST_ASSERT_EQUAL_INT(1, lo.num_cores);

    TEST_ASSERT_TRUE(cli_parse(&hi, 3, hi_argv));
    TEST_ASSERT_EQUAL_INT(VELO_CONFIG_MAX_SCHEDULERS, hi.num_cores);
}

void
test_cores_below_range_rejected(void)
{
    CliConfig config;
    char *argv[] = {"velo", "--cores", "0"};

    TEST_ASSERT_FALSE(cli_parse(&config, 3, argv));
}

void
test_cores_above_range_rejected(void)
{
    CliConfig config;
    char buf[8];
    char *argv[] = {"velo", "--cores", buf};

    snprintf(buf, sizeof(buf), "%d", VELO_CONFIG_MAX_SCHEDULERS + 1);

    TEST_ASSERT_FALSE(cli_parse(&config, 3, argv));
}

void
test_env_out_of_range_rejected(void)
{
    CliConfig config;
    char *argv[] = {"velo"};

    /* The constraint is the single source of truth regardless of value source:
     * an out-of-range environment value is rejected just like a CLI one. */
    setenv("VELO_CORES", "9999", 1);
    TEST_ASSERT_FALSE(cli_parse(&config, 1, argv));
}

void
test_malformed_int_is_not_a_range_error(void)
{
    CliConfig config;
    char *argv[] = {"velo"};

    /* A non-numeric value keeps the (valid) default, so parsing still succeeds.
     */
    setenv("VELO_CORES", "notanumber", 1);
    TEST_ASSERT_TRUE(cli_parse(&config, 1, argv));
    TEST_ASSERT_EQUAL_INT(4, config.num_cores);
}

void
test_cli_in_range_overrides_out_of_range_env(void)
{
    CliConfig config;

    /* The command line wins over the environment, so an in-range CLI value
     * rescues an otherwise-rejected out-of-range env value. */
    setenv("VELO_CORES", "9999", 1);
    PARSE(&config, "--cores", "8");

    TEST_ASSERT_EQUAL_INT(8, config.num_cores);
}

void
test_overflowing_int_is_rejected(void)
{
    CliConfig config;
    char *argv[] = {"velo", "--cores", "4294967304"};

    /* A numeric value too large for `int` clamps to INT_MAX, which the range
     * check rejects rather than wrapping into an accidentally-valid value. */
    TEST_ASSERT_FALSE(cli_parse(&config, 3, argv));
}

void
test_int_spellings_the_heap_reader_refuses_are_malformed(void)
{
    /* The tool and a compiled app (velo_ptrie_heap_parse_reserve_gb) must
     * agree: a leading '+' or blank, trailing text, and a bare '-' are not
     * integers, so the value is left at the default (not given). */
    static const char *const bad[] = {"+2", " 2", "2 ",  "2x",
                                      "-",  "",   "0x2", "\t2"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CliConfig config;
        char *argv[] = {"velo"};

        clear_velo_env();
        setenv("VELO_CORES", bad[i], 1);
        TEST_ASSERT_TRUE(cli_parse(&config, 1, argv));
        TEST_ASSERT_EQUAL_INT(4, config.num_cores);
        TEST_ASSERT_FALSE(config.num_cores_given);
    }
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CliConfig config;
        char *argv[] = {"velo", "--cores", (char *)bad[i]};

        clear_velo_env();
        cli_parse(&config, 3, argv);
        TEST_ASSERT_EQUAL_INT(4, config.num_cores);
        TEST_ASSERT_FALSE(config.num_cores_given);
    }
}

void
test_int_plain_and_negative_spellings(void)
{
    CliConfig config;
    char *argv[] = {"velo"};

    clear_velo_env();
    setenv("VELO_CORES", "007", 1);
    TEST_ASSERT_TRUE(cli_parse(&config, 1, argv));
    TEST_ASSERT_EQUAL_INT(7, config.num_cores);
    /* A negative number parses, then fails the spec's range check. */
    setenv("VELO_CORES", "-3", 1);
    TEST_ASSERT_FALSE(cli_parse(&config, 1, argv));
}

void
test_mbox_capacity_defaults_to_compile_time(void)
{
    CliConfig config;
    char *argv[] = {"velo"};

    cli_parse(&config, 1, argv);
    TEST_ASSERT_EQUAL_INT(VELO_CONFIG_MBOX_CAPACITY, config.mbox_capacity);
}

void
test_mbox_capacity_power_of_two_accepted(void)
{
    CliConfig config;
    char *argv[] = {"velo", "--mbox-capacity", "256"};

    TEST_ASSERT_TRUE(cli_parse(&config, 3, argv));
    TEST_ASSERT_EQUAL_INT(256, config.mbox_capacity);
}

void
test_mbox_capacity_non_power_of_two_rejected(void)
{
    CliConfig config;
    char *argv[] = {"velo", "--mbox-capacity", "100"};

    /* The spec constraint requires a power of two >= 2. */
    TEST_ASSERT_FALSE(cli_parse(&config, 3, argv));
}

void
test_cli_syslog_flag_enables_syslog(void)
{
    CliConfig config;
    PARSE(&config, "--syslog");
    TEST_ASSERT_TRUE(config.syslog);
}

void
test_cli_stderr_to_syslog_flag_enables_stderr_to_syslog(void)
{
    CliConfig config;
    PARSE(&config, "--stderr-to-syslog");
    TEST_ASSERT_TRUE(config.stderr_to_syslog);
}

void
test_env_sets_syslog(void)
{
    CliConfig config;
    char *argv[] = {"velo"};

    setenv("VELO_SYSLOG", "1", 1);
    cli_parse(&config, 1, argv);

    TEST_ASSERT_TRUE(config.syslog);
}

void
test_env_sets_stderr_to_syslog(void)
{
    CliConfig config;
    char *argv[] = {"velo"};

    setenv("VELO_STDERR_TO_SYSLOG", "true", 1);
    cli_parse(&config, 1, argv);

    TEST_ASSERT_TRUE(config.stderr_to_syslog);
}

/* ========================================================================== */
/* Positional boundary: -v/--version/-- vs. the script's OWN argv (#289)     */
/* ========================================================================== */

/* velo's own -v/--version, seen BEFORE any positional, sets show_version and
 * leaves no script_path — the ordinary `velo -v` / `velo --version` case. */
void
test_dash_v_before_positional_sets_show_version(void)
{
    CliConfig config;
    PARSE(&config, "-v");
    TEST_ASSERT_TRUE(config.show_version);
    TEST_ASSERT_NULL(config.script_path);
}

void
test_long_version_before_positional_sets_show_version(void)
{
    CliConfig config;
    PARSE(&config, "--version");
    TEST_ASSERT_TRUE(config.show_version);
    TEST_ASSERT_NULL(config.script_path);
}

/* gitea #289: once the script path is found, the loop has already stopped
 * scanning for velo's OWN options -- a `-v` after it is the SCRIPT's, so it
 * must land in prog_argv untouched and show_version must stay false. This is
 * the shape that used to reach main.c's independent argv re-scan and print
 * velo's own version instead of ever running the script. */
void
test_dash_v_after_script_path_is_program_arg(void)
{
    CliConfig config;
    PARSE(&config, "prog.velo", "-v");
    TEST_ASSERT_FALSE(config.show_version);
    TEST_ASSERT_EQUAL_STRING("prog.velo", config.script_path);
    TEST_ASSERT_EQUAL_INT(1, config.prog_argc);
    TEST_ASSERT_EQUAL_STRING("-v", config.prog_argv[0]);
}

void
test_long_version_after_script_path_is_program_arg(void)
{
    CliConfig config;
    PARSE(&config, "prog.velo", "--version");
    TEST_ASSERT_FALSE(config.show_version);
    TEST_ASSERT_EQUAL_STRING("prog.velo", config.script_path);
    TEST_ASSERT_EQUAL_INT(1, config.prog_argc);
    TEST_ASSERT_EQUAL_STRING("--version", config.prog_argv[0]);
}

/* A velo option BEFORE the script still works exactly as before -- only a
 * script's OWN -v/--version, which used to be swallowed, changed. */
void
test_option_before_script_path_still_parses(void)
{
    CliConfig config;
    PARSE(&config, "--log-level", "debug", "prog.velo", "a");
    TEST_ASSERT_EQUAL_STRING("debug", config.log_level);
    TEST_ASSERT_EQUAL_STRING("prog.velo", config.script_path);
    TEST_ASSERT_EQUAL_INT(1, config.prog_argc);
    TEST_ASSERT_EQUAL_STRING("a", config.prog_argv[0]);
}

/* `--` explicitly ends velo's own options: the very next token becomes the
 * script path even though it looks like a flag, and show_version is never
 * set for a `-v`/`--version` that arrives this way. */
void
test_double_dash_terminator_admits_flag_like_script_path(void)
{
    CliConfig config;
    PARSE(&config, "--", "-v", "extra");
    TEST_ASSERT_FALSE(config.show_version);
    TEST_ASSERT_EQUAL_STRING("-v", config.script_path);
    TEST_ASSERT_EQUAL_INT(1, config.prog_argc);
    TEST_ASSERT_EQUAL_STRING("extra", config.prog_argv[0]);
}

/* `--` with a normal script name still works, and everything after the
 * script is untouched program argv (unaffected by `--` a second time). */
void
test_double_dash_terminator_then_ordinary_script(void)
{
    CliConfig config;
    PARSE(&config, "--", "prog.velo", "--log-level", "debug");
    TEST_ASSERT_FALSE(config.show_version);
    TEST_ASSERT_EQUAL_STRING("prog.velo", config.script_path);
    TEST_ASSERT_EQUAL_INT(2, config.prog_argc);
    TEST_ASSERT_EQUAL_STRING("--log-level", config.prog_argv[0]);
    TEST_ASSERT_EQUAL_STRING("debug", config.prog_argv[1]);
}

/* A trailing `--` with nothing after it leaves no script (nothing to run),
 * rather than reading past the end of argv. */
void
test_double_dash_with_nothing_after_leaves_no_script(void)
{
    CliConfig config;
    PARSE(&config, "--");
    TEST_ASSERT_NULL(config.script_path);
    TEST_ASSERT_EQUAL_INT(0, config.prog_argc);
    TEST_ASSERT_NULL(config.prog_argv);
}

/* ========================================================================== */
/* Main                                                                       */
/* ========================================================================== */

/* ========================================================================== */
/* --param: the repeatable option                                             */
/* ========================================================================== */

/* Every occurrence appends, in command-line order, inline or separate. */
void
test_param_is_repeatable_in_order(void)
{
    CliConfig config;
    PARSE(&config, "--param", "n=1", "--param=s=a b", "prog.velo", "--param",
          "x=2");
    TEST_ASSERT_TRUE(config.param_given);
    TEST_ASSERT_EQUAL_INT(2, config.param.count);
    TEST_ASSERT_EQUAL_STRING("n=1", config.param.items[0]);
    TEST_ASSERT_EQUAL_STRING("s=a b", config.param.items[1]);
    /* After the script path it is the PROGRAM's argument. */
    TEST_ASSERT_EQUAL_INT(2, config.prog_argc);
}

/* No VELO_PARAM: an inherited one would change what a compile bakes in
 * without showing on its command line. */
void
test_param_is_never_read_from_the_environment(void)
{
    setenv("VELO_PARAM", "n=5", 1);
    CliConfig config;
    char *argv[] = {"velo"};
    TEST_ASSERT_TRUE(cli_parse(&config, 1, argv));
    TEST_ASSERT_EQUAL_INT(0, config.param.count);
    TEST_ASSERT_FALSE(config.param_given);
}

/* No VELO_OUTPUT: an inherited one would redirect every --emit-exe below it.
 */
void
test_output_is_never_read_from_the_environment(void)
{
    setenv("VELO_OUTPUT", "elsewhere", 1);
    CliConfig config;
    char *argv[] = {"velo"};
    TEST_ASSERT_TRUE(cli_parse(&config, 1, argv));
    unsetenv("VELO_OUTPUT");
    TEST_ASSERT_NULL(config.output);
    TEST_ASSERT_FALSE(config.output_given);
}

/* No VELO_EMIT_EXE: an inherited one would build every program below it
 * instead of running it. */
void
test_emit_exe_is_never_read_from_the_environment(void)
{
    setenv("VELO_EMIT_EXE", "1", 1);
    CliConfig config;
    char *argv[] = {"velo"};
    TEST_ASSERT_TRUE(cli_parse(&config, 1, argv));
    unsetenv("VELO_EMIT_EXE");
    TEST_ASSERT_FALSE(config.emit_exe);
    TEST_ASSERT_FALSE(config.emit_exe_given);
}

/* No VELO_TEST, VELO_ONLY, VELO_LIST, VELO_NATIVE or VELO_BOTH: an inherited
 * VELO_TEST would run tests in place of every program below it (gitea #13). */
void
test_test_family_is_never_read_from_the_environment(void)
{
    setenv("VELO_TEST", "1", 1);
    setenv("VELO_ONLY", "x*", 1);
    setenv("VELO_LIST", "1", 1);
    setenv("VELO_NATIVE", "1", 1);
    setenv("VELO_BOTH", "1", 1);
    CliConfig config;
    char *argv[] = {"velo"};
    TEST_ASSERT_TRUE(cli_parse(&config, 1, argv));
    unsetenv("VELO_TEST");
    unsetenv("VELO_ONLY");
    unsetenv("VELO_LIST");
    unsetenv("VELO_NATIVE");
    unsetenv("VELO_BOTH");
    TEST_ASSERT_FALSE(config.test);
    TEST_ASSERT_NULL(config.only);
    TEST_ASSERT_FALSE(config.list_tests);
    TEST_ASSERT_FALSE(config.native);
    TEST_ASSERT_FALSE(config.both);
}

/* `velo --test` takes paths, and velo's own options may follow them: the
 * paths read as script_path + prog_argv, the options still apply. */
void
test_test_paths_may_precede_options(void)
{
    CliConfig config;
    char *argv[] = {"velo", "--test", "a", "b.velo", "--json"};
    TEST_ASSERT_TRUE(cli_parse(&config, 5, argv));
    TEST_ASSERT_TRUE(config.test);
    TEST_ASSERT_TRUE(config.json);
    TEST_ASSERT_EQUAL_STRING("a", config.script_path);
    TEST_ASSERT_EQUAL_INT(1, config.prog_argc);
    TEST_ASSERT_EQUAL_STRING("b.velo", config.prog_argv[0]);
}

/* `-o` is --output's short spelling. */
void
test_output_short_option(void)
{
    CliConfig config;
    char *argv[] = {"velo", "--emit-exe", "-o", "app", "prog.velo"};
    TEST_ASSERT_TRUE(cli_parse(&config, 5, argv));
    TEST_ASSERT_TRUE(config.emit_exe);
    TEST_ASSERT_EQUAL_STRING("app", config.output);
}

/* Past CLI_LIST_MAX values the option is refused, not truncated. */
void
test_param_past_the_cap_is_refused(void)
{
    char *argv[2 + 2 * (CLI_LIST_MAX + 1)];
    int argc = 0;
    argv[argc++] = "velo";
    for (int i = 0; i < CLI_LIST_MAX + 1; i++) {
        argv[argc++] = "--param";
        argv[argc++] = "n=1";
    }
    CliConfig config;
    TEST_ASSERT_FALSE(cli_parse(&config, argc, argv));
    TEST_ASSERT_EQUAL_INT(CLI_LIST_MAX, config.param.count);
}

#ifdef VELO_CLI_DOC_PATH
/* docs/cli.md is generated (tools/docgen/cli.sh), and its Environment column
 * restates cli_env_exempt: an option the code never reads from the
 * environment must say `never` there, and every other row must name exactly
 * VELO_<LONG_OPT>. */
static void
test_cli_doc_environment_column_matches_cli_env_exempt(void)
{
    for (size_t o = 0; o < CLI_OPTION_COUNT; o++) {
        FILE *fp = fopen(VELO_CLI_DOC_PATH, "r");
        TEST_ASSERT_NOT_NULL(fp);
        const cli_option_t *opt = &cli_options[o];
        char key[96];
        char name[64];
        char want[96];
        char line[4096];
        bool found = false;
        (void)snprintf(key, sizeof(key), "| `--%s` |", opt->lopt);
        cli_env_name(opt->lopt, name, sizeof(name));
        (void)snprintf(want, sizeof(want), "| `%s` |", name);
        while (fgets(line, sizeof(line), fp) != NULL) {
            const char *row = strstr(line, key);
            if (row == NULL) {
                continue;
            }
            found = true;
            if (cli_env_exempt(opt)) {
                TEST_ASSERT_NOT_NULL_MESSAGE(strstr(row, "| never |"),
                                             opt->lopt);
                TEST_ASSERT_NULL_MESSAGE(strstr(row, want), opt->lopt);
            } else {
                TEST_ASSERT_NOT_NULL_MESSAGE(strstr(row, want), opt->lopt);
                TEST_ASSERT_NULL_MESSAGE(strstr(row, "| never |"), opt->lopt);
            }
            break;
        }
        (void)fclose(fp);
        TEST_ASSERT_TRUE_MESSAGE(found, opt->lopt);
    }
}
#endif

int
main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_defaults_apply_with_no_env_no_args);
    RUN_TEST(test_every_option_has_a_generated_given_flag);
    RUN_TEST(test_log_level_given_tells_a_set_level_from_the_default);

    RUN_TEST(test_env_sets_string_option);
    RUN_TEST(test_env_sets_int_option);
    RUN_TEST(test_env_invalid_int_keeps_default);
    RUN_TEST(test_env_name_maps_hyphen_to_underscore);

    RUN_TEST(test_env_bool_truthy_values_enable_flag);
    RUN_TEST(test_env_bool_non_truthy_value_leaves_flag_false);

    RUN_TEST(test_cli_arg_overrides_env_separate_value);
    RUN_TEST(test_cli_arg_overrides_env_inline_value);
    RUN_TEST(test_cli_flag_overrides_env_false);

    RUN_TEST(test_cli_syslog_flag_enables_syslog);
    RUN_TEST(test_cli_stderr_to_syslog_flag_enables_stderr_to_syslog);
    RUN_TEST(test_env_sets_syslog);
    RUN_TEST(test_env_sets_stderr_to_syslog);

    RUN_TEST(test_log_level_missing_value_does_not_crash);

    RUN_TEST(test_valid_value_parses_ok);
    RUN_TEST(test_cpu_affinity_defaults_off_and_takes_the_policies);
    RUN_TEST(test_cpu_affinity_refuses_an_unknown_policy);
    RUN_TEST(test_cpu_affinity_takes_a_cpu_list_and_refuses_a_bad_one);
    RUN_TEST(test_cores_at_bounds_accepted);
    RUN_TEST(test_cores_below_range_rejected);
    RUN_TEST(test_cores_above_range_rejected);
    RUN_TEST(test_env_out_of_range_rejected);
    RUN_TEST(test_malformed_int_is_not_a_range_error);
    RUN_TEST(test_cli_in_range_overrides_out_of_range_env);
    RUN_TEST(test_overflowing_int_is_rejected);
    RUN_TEST(test_int_spellings_the_heap_reader_refuses_are_malformed);
    RUN_TEST(test_int_plain_and_negative_spellings);

    RUN_TEST(test_mbox_capacity_defaults_to_compile_time);
    RUN_TEST(test_mbox_capacity_power_of_two_accepted);
    RUN_TEST(test_mbox_capacity_non_power_of_two_rejected);

    RUN_TEST(test_dash_v_before_positional_sets_show_version);
    RUN_TEST(test_long_version_before_positional_sets_show_version);
    RUN_TEST(test_dash_v_after_script_path_is_program_arg);
    RUN_TEST(test_long_version_after_script_path_is_program_arg);
    RUN_TEST(test_option_before_script_path_still_parses);
    RUN_TEST(test_double_dash_terminator_admits_flag_like_script_path);
    RUN_TEST(test_double_dash_terminator_then_ordinary_script);
    RUN_TEST(test_double_dash_with_nothing_after_leaves_no_script);

    RUN_TEST(test_param_is_repeatable_in_order);
    RUN_TEST(test_param_is_never_read_from_the_environment);
    RUN_TEST(test_output_is_never_read_from_the_environment);
    RUN_TEST(test_emit_exe_is_never_read_from_the_environment);
    RUN_TEST(test_test_family_is_never_read_from_the_environment);
    RUN_TEST(test_test_paths_may_precede_options);
    RUN_TEST(test_output_short_option);
    RUN_TEST(test_param_past_the_cap_is_refused);

#ifdef VELO_CLI_DOC_PATH
    RUN_TEST(test_cli_doc_environment_column_matches_cli_env_exempt);
#endif

    return UNITY_END();
}
