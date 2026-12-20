/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file cli.c
 * @brief Command-line interface implementation using X-macros.
 *
 * The option spec (velo/cli_options.spec) is expanded into a runtime descriptor
 * table; the defaults, --help text, and parser are then all driven from that
 * one table. Parsing logic is written once: cli_store() converts and assigns a
 * value into the config by (type, offset), so adding an option needs only a
 * spec row.
 */

#include "velo/cli.h"

#include <ctype.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/config.h"
#include "velo/core/cpu_topology.h" /* the --cpu-affinity validator */
#include "velo/decimal.h"
#include "velo/hashkey.h" /* the --hash / --hash-seed validators */
#include "velo/profile.h" /* the --profile validator */
#include "velo/text_out.h"

/* Runtime tag mirroring the spec `type` token. */
typedef enum {
    CLI_TYPE_BOOL,
    CLI_TYPE_INT,
    CLI_TYPE_STR,
    CLI_TYPE_LIST,
} cli_type_t;

/*
 * Per-option validators generated from the spec's `valid` column. The
 * expression names the candidate value `v` (the option's C type); `slot` is the
 * stored value to check. A row with `valid` == true compiles to a constant
 * `true` (the unused `v` is silenced).
 */
#define X(sopt, lopt, field, type, nargs, def, valid, help)                    \
    static bool cli_validate_##field(const void *slot)                         \
    {                                                                          \
        CLI_CTYPE_##type v = *(const CLI_CTYPE_##type *)slot;                  \
        (void)v;                                                               \
        return (valid);                                                        \
    }
#include "velo/cli_options.spec"
#undef X

/* One descriptor per option, generated straight from the spec. */
typedef struct {
    char sopt;
    const char *lopt;
    cli_type_t type;
    int nargs;
    size_t offset;
    size_t given_offset;
    bool (*validate)(const void *slot);
    const char *help;
} cli_option_t;

static const cli_option_t cli_options[] = {
#define X(sopt, lopt, field, type, nargs, def, valid, help)                    \
    {sopt,                                                                     \
     lopt,                                                                     \
     CLI_TYPE_##type,                                                          \
     nargs,                                                                    \
     offsetof(CliConfig, field),                                               \
     offsetof(CliConfig, field##_given),                                       \
     cli_validate_##field,                                                     \
     help},
#include "velo/cli_options.spec"
#undef X
};

#define CLI_OPTION_COUNT (sizeof(cli_options) / sizeof(cli_options[0]))

/* Initialize configuration with the defaults declared in the spec. */
void
cli_init_defaults(CliConfig *config)
{
#define X(sopt, lopt, field, type, nargs, def, valid, help)                    \
    config->field = (def);                                                     \
    config->field##_given = false;
#include "velo/cli_options.spec"
#undef X
    config->script_path = NULL;
    config->prog_argc = 0;
    config->prog_argv = NULL;
    config->show_version = false;
}

/* The value placeholder shown after an option in --help. */
static const char *
cli_metavar(cli_type_t type)
{
    switch (type) {
    case CLI_TYPE_INT:
        return "=<int>";
    case CLI_TYPE_STR:
        return "=<str>";
    case CLI_TYPE_LIST:
        return "=<str>...";
    case CLI_TYPE_BOOL:
        break;
    }
    return "";
}

/* Case-insensitive string equality (avoids the non-C11 strcasecmp). */
static bool
cli_str_ieq(const char *lhs, const char *rhs)
{
    size_t n = strlen(rhs);
    if (strlen(lhs) != n) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (tolower((unsigned char)lhs[i]) != tolower((unsigned char)rhs[i])) {
            return false;
        }
    }
    return true;
}

/* Interpret an environment value as a boolean (true tokens: 1/true/yes/on). */
static bool
cli_parse_bool(const char *value)
{
    return cli_str_ieq(value, "1") || cli_str_ieq(value, "true") ||
           cli_str_ieq(value, "yes") || cli_str_ieq(value, "on");
}

/*
 * Parse `text` as an optional '-' and decimal digits (velo_parse_decimal's
 * grammar for the digits, so the tool and a compiled app read a VELO_* count
 * alike). A '-' parses so the option's validator rejects the number with its
 * usage error; a value that does not fit `int` clamps to the int extreme for
 * the same reason. Returns false for a malformed value.
 */
static bool
cli_parse_int(const char *text, int *out)
{
    bool neg = (text[0] == '-');
    uint32_t mag = 0;

    if (!velo_parse_decimal(text + (neg ? 1 : 0), &mag)) {
        return false;
    }
    if (neg) {
        *out = (mag > (uint32_t)INT_MAX) ? INT_MIN : -(int)mag;
    } else {
        *out = (mag > (uint32_t)INT_MAX) ? INT_MAX : (int)mag;
    }
    return true;
}

/*
 * Convert `value` per the option's type and store it into config by offset,
 * then check it against the option's spec validation expression. For a BOOL, a
 * NULL value means "flag present" (true); a non-NULL value is parsed for
 * truthiness, as when the option arrives from an environment var. Returns false
 * (after emitting a uniform diagnostic) when the stored value is out of range;
 * a malformed integer is not an error — it leaves the prior value intact.
 */
static bool
cli_store(CliConfig *config, const cli_option_t *opt, const char *value)
{
    void *slot = (char *)config + opt->offset;
    /* Did this call actually WRITE the slot? A malformed INT leaves the
     * prior value and must not read as "given" (review-measured: `VELO_CORES=`
     * — the usual way to unset a variable — and `--cores abc` both ran a
     * .velo program on the spec's default 4 cores before this flag was keyed
     * on the write). */
    bool stored = true;

    switch (opt->type) {
    case CLI_TYPE_BOOL:
        *(bool *)slot = (value == NULL) ? true : cli_parse_bool(value);
        break;
    case CLI_TYPE_INT:
        stored = false;
        if (value != NULL) {
            int parsed = 0;
            /* Only overwrite on a strictly formed integer; a malformed
             * value leaves the current (default or prior) setting intact. */
            if (cli_parse_int(value, &parsed)) {
                *(int *)slot = parsed;
                stored = true;
            }
        }
        break;
    case CLI_TYPE_STR:
        if (value != NULL) {
            *(const char **)slot = value;
        }
        break;
    case CLI_TYPE_LIST: {
        cli_list_t *list = (cli_list_t *)slot;
        if (value == NULL) {
            stored = false;
        } else if (list->count == CLI_LIST_MAX) {
            velo_text_printf(stderr,
                             "Error: --%s is given more than %d times\n",
                             opt->lopt, CLI_LIST_MAX);
            return false;
        } else {
            list->items[list->count++] = value;
        }
        break;
    }
    }

    if (!opt->validate(slot)) {
        velo_text_printf(stderr, "Error: invalid value for --%s: %s\n",
                         opt->lopt, (value != NULL) ? value : "");
        return false;
    }
    /* Only a value that was actually stored counts (see `stored`). */
    if (stored) {
        *(bool *)((char *)config + opt->given_offset) = true;
    }
    return true;
}

/* Render one aligned "    -x, --long<metavar>  help" line. */
static void
cli_print_option(char sopt, const char *lopt, const char *metavar,
                 const char *help)
{
    char left[64];

    if (sopt != '\0') {
        snprintf(left, sizeof(left), "-%c, --%s%s", sopt, lopt, metavar);
    } else {
        snprintf(left, sizeof(left), "    --%s%s", lopt, metavar);
    }
    velo_text_printf(stdout, "    %-22s %s\n", left, help);
}

/* Print help message - options from the table, specials spelled out. */
static void
cli_print_help(void)
{
    velo_text_printf(stdout,
                     "Usage: velo [options] [script.velo] [program args...]\n");
    velo_text_printf(stdout, "Velo - C11 cooperative multitasking runtime\n\n");
    velo_text_printf(
        stdout,
        "A .velosh script argument runs its lines through the velo shell "
        "and exits\nwith the script's status (docs/shell.md).\n\n");
    velo_text_printf(
        stdout,
        "velo's own options come BEFORE the script path; everything after "
        "it belongs\nto the program (sys.args() / main(args)), including "
        "any '-v'/'--help' of its\nown. A bare '--' ends velo's own "
        "options explicitly, even before the script\npath.\n\n");
    velo_text_printf(stdout, "Options:\n");

    for (size_t o = 0; o < CLI_OPTION_COUNT; o++) {
        const cli_option_t *opt = &cli_options[o];
        cli_print_option(opt->sopt, opt->lopt, cli_metavar(opt->type),
                         opt->help);
    }

    /* Specials: not stored in CliConfig, handled by the parser / main.c. */
    cli_print_option('h', "help", "", "Show this help message");
    cli_print_option('v', "version", "", "Show version information");
    velo_text_printf(
        stdout,
        "\nWorker schedulers (also called OS threads) execute Velo tasks "
        "cooperatively.\n");
    velo_text_printf(
        stdout,
        "\nEach option can also be set via an environment variable named "
        "VELO_<OPTION>\n(uppercased, '-' as '_'), e.g. VELO_LOG_LEVEL or "
        "VELO_CORES. Command-line\narguments override the environment. "
        "--serve, --emit-exe, --output, --param and the --new family are\n"
        "never read from the environment.\n");
}

/*
 * Does `arg` select the option (sopt/lopt)? On a "--long=value" match the
 * inline value is returned through *inline_value; otherwise it is set to NULL
 * and the caller may consume the next argv as the value.
 */
static bool
cli_opt_matches(const char *arg, char sopt, const char *lopt,
                const char **inline_value)
{
    *inline_value = NULL;

    if (sopt != '\0' && arg[0] == '-' && arg[1] == sopt && arg[2] == '\0') {
        return true;
    }

    if (strncmp(arg, "--", 2) == 0) {
        size_t lopt_len = strlen(lopt);
        if (strncmp(arg + 2, lopt, lopt_len) == 0) {
            char term = arg[2 + lopt_len];
            if (term == '\0') {
                return true;
            }
            if (term == '=') {
                *inline_value = arg + 2 + lopt_len + 1;
                return true;
            }
        }
    }

    return false;
}

/*
 * Derive an option's environment variable name into `buf`: the long option
 * uppercased with '-' turned into '_' and a "VELO_" prefix (e.g. "log-level"
 * becomes "VELO_LOG_LEVEL"). The name is truncated if it would overflow `buf`.
 */
static void
cli_env_name(const char *lopt, char *buf, size_t bufsize)
{
    const char prefix[] = "VELO_";
    size_t n = 0;

    for (size_t p = 0; prefix[p] != '\0' && n + 1 < bufsize; p++) {
        buf[n++] = prefix[p];
    }
    for (size_t j = 0; lopt[j] != '\0' && n + 1 < bufsize; j++) {
        char c = lopt[j];
        buf[n++] = (char)((c == '-') ? '_' : toupper((unsigned char)c));
    }
    buf[n] = '\0';
}

/* An option no environment variable may set: an inherited VELO_SERVE would
 * turn every run below it into a daemon, an inherited VELO_EMIT_EXE would
 * build every program below it instead of running it, an inherited
 * VELO_OUTPUT would redirect every --emit-exe below it, an inherited
 * VELO_NEW would write files on every run (and VELO_LIST_TEMPLATES,
 * VELO_TEMPLATE, VELO_FORCE would take every run over, so the --new family
 * is exempt whole), and an inherited VELO_PARAM would change what every
 * compile below it bakes in, unseen on its command line (a repeatable
 * option has no one-variable spelling either). An inherited VELO_TEST would
 * run tests in place of every program below it, so the --test family
 * (--test, --only, --list, --native, --both) is exempt whole. */
static bool
cli_env_exempt(const cli_option_t *opt)
{
    return strcmp(opt->lopt, "serve") == 0 ||
           strcmp(opt->lopt, "emit-exe") == 0 ||
           strcmp(opt->lopt, "output") == 0 || strcmp(opt->lopt, "new") == 0 ||
           strcmp(opt->lopt, "template") == 0 ||
           strcmp(opt->lopt, "force") == 0 ||
           strcmp(opt->lopt, "list-templates") == 0 ||
           strcmp(opt->lopt, "test") == 0 || strcmp(opt->lopt, "only") == 0 ||
           strcmp(opt->lopt, "list") == 0 || strcmp(opt->lopt, "native") == 0 ||
           strcmp(opt->lopt, "both") == 0 || opt->type == CLI_TYPE_LIST;
}

/* An option whose variable the runtime reads itself, so the parser does not:
 * VELO_HASH, VELO_HASH_SEED and VELO_PROFILE are velo_hash_init's
 * (velo/hashkey.h, velo/profile.h), which every process runs at load, an
 * emitted program too. Read here as well, a malformed one would be reported
 * twice and an inherited VELO_HASH or VELO_PROFILE would be baked into an
 * --emit-exe build, unseen on its command line. */
static bool
cli_env_read_by_runtime(const cli_option_t *opt)
{
    return strcmp(opt->lopt, "hash") == 0 ||
           strcmp(opt->lopt, "hash-seed") == 0 ||
           strcmp(opt->lopt, "profile") == 0;
}

/*
 * Apply environment variables over the defaults, before command-line parsing,
 * so that conflicting command-line arguments win. Each option reads from
 * VELO_<UPPER_LONG_OPT>; unset variables leave the current value untouched.
 * Returns false if any value fails its spec validation.
 */
static bool
cli_apply_env(CliConfig *config)
{
    bool ok = true;

    for (size_t o = 0; o < CLI_OPTION_COUNT; o++) {
        const cli_option_t *opt = &cli_options[o];
        char name[64];
        const char *value;

        if (cli_env_exempt(opt) || cli_env_read_by_runtime(opt)) {
            continue;
        }
        cli_env_name(opt->lopt, name, sizeof(name));
        value = getenv(name);
        if (value != NULL && !cli_store(config, opt, value)) {
            ok = false;
        }
    }
    return ok;
}

/* `velo --test`'s paths, which velo's own options may follow; a process
 * parses its command line once. */
#define CLI_TEST_PATHS_MAX 256
static char *g_test_paths[CLI_TEST_PATHS_MAX];

/* Parse command-line arguments straight from the descriptor table. */
bool
cli_parse(CliConfig *config, int argc, char *argv[])
{
    bool ok;

    cli_init_defaults(config);
    ok = cli_apply_env(config);

    int test_paths = 0; /* g_test_paths[0 ..] */
    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];

        /* `--` is the explicit terminator (the `python script.py -- -v`
         * convention): everything after it is the script (even the very
         * next token, however flag-like it looks) and none of it is
         * examined as one of velo's own options. Checked first; the loop
         * breaks at the script path, so no script path is set here yet, and
         * `--` itself is never silently swallowed as an unmatched, unstored
         * option. */
        if (strcmp(arg, "--") == 0) {
            if (i + 1 < argc) {
                config->script_path = argv[i + 1];
                config->prog_argc = argc - i - 2;
                config->prog_argv = config->prog_argc > 0 ? &argv[i + 2] : NULL;
            }
            break;
        }

        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            cli_print_help();
            exit(0);
        }
        if (strcmp(arg, "--version") == 0 || strcmp(arg, "-v") == 0) {
            /* Record the request; the banner itself is printed by main.c
             * once parsing finishes. Setting this HERE — inside the same
             * loop that stops at the first positional — is what keeps a
             * script's OWN `-v`/`--version` from being read as
             * velo's: once `config->script_path` is set the loop has
             * already broken, so this arm is never reached for anything
             * after the script path, so a script's own `-v` is never read as
             * velo's. */
            config->show_version = true;
            continue;
        }

        bool matched = false;
        for (size_t o = 0; o < CLI_OPTION_COUNT; o++) {
            const cli_option_t *opt = &cli_options[o];
            const char *inline_value;

            if (!cli_opt_matches(arg, opt->sopt, opt->lopt, &inline_value)) {
                continue;
            }

            if (opt->nargs == 0) {
                ok = cli_store(config, opt, NULL) && ok;
            } else if (inline_value != NULL) {
                ok = cli_store(config, opt, inline_value) && ok;
            } else if (i + 1 < argc) {
                ok = cli_store(config, opt, argv[++i]) && ok;
            }
            matched = true;
            break;
        }

        if (!matched && arg[0] != '-' && config->test) {
            /* `velo --test` takes paths, not program arguments: velo's own
             * options may follow them (`velo --test dir --json`). The paths
             * are gathered in order, to read as script_path + prog_argv. */
            if (test_paths == CLI_TEST_PATHS_MAX) {
                velo_text_printf(stderr,
                                 "velo: --test takes at most %d "
                                 "paths\n",
                                 CLI_TEST_PATHS_MAX);
                ok = false;
                break;
            }
            g_test_paths[test_paths++] = argv[i];
            continue;
        }
        /* The first non-option argument is the script path; everything AFTER
         * it belongs to the PROGRAM, not to velo (the conventional
         * `velo [flags] prog.velo [prog args]`), so stop parsing velo flags
         * there and hand the rest to the `sys` module via prog_argv. Option
         * values were already consumed above, so anything left that does not
         * start with '-' is a genuine positional. */
        if (!matched && arg[0] != '-' && config->script_path == NULL) {
            config->script_path = arg;
            config->prog_argc = argc - i - 1;
            config->prog_argv = config->prog_argc > 0 ? &argv[i + 1] : NULL;
            break;
        }
    }
    if (config->test && test_paths > 0 && config->script_path == NULL) {
        config->script_path = g_test_paths[0];
        config->prog_argc = test_paths - 1;
        config->prog_argv = config->prog_argc > 0 ? &g_test_paths[1] : NULL;
    }

    return ok;
}
