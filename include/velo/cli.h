/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file cli.h
 * @brief Command-line interface configuration using X-macros.
 *
 * Every option lives in velo/cli_options.spec. This header turns that table
 * into the CliConfig struct; cli.c turns the same table into the defaults,
 * the --help text, and the parser. No option is ever spelled out twice.
 */

#ifndef VELO_CLI_H
#define VELO_CLI_H

#include <stdbool.h>

/* Map an option `type` token from the spec to its C storage type. */
#define CLI_CTYPE_BOOL bool
#define CLI_CTYPE_INT int
/* A typedef: cli.c spells `const CLI_CTYPE_<type>`, and a macro would repeat
 * the qualifier. */
typedef const char *cli_str_t;
#define CLI_CTYPE_STR cli_str_t
/* A REPEATABLE option: every occurrence appends its value, in command-line
 * order. The values borrow argv. */
#define CLI_LIST_MAX 64
typedef struct {
    const char *items[CLI_LIST_MAX];
    int count;
} cli_list_t;
#define CLI_CTYPE_LIST cli_list_t

/* Generate the configuration struct directly from the option table. */
// built once per process; field order follows the CLI spec, never reordered
// for padding
// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
typedef struct {
#define X(sopt, lopt, field, type, nargs, def, valid, help)                    \
    CLI_CTYPE_##type field;                                                    \
    bool field##_given;
#include "velo/cli_options.spec"
#undef X
    /* First positional (non-option) argument: a script path to run, or NULL.
     * Not part of the option spec — captured directly by cli_parse. */
    const char *script_path;
    /* The program's own arguments: everything on the command line AFTER the
     * script path (velo's flags come before it, the program's after — the
     * conventional `velo [flags] prog.velo [prog args]`). Borrowed from argv,
     * which lives for the process. prog_argc 0 / prog_argv NULL when none. The
     * `sys` module surfaces these as args(). */
    int prog_argc;
    char **prog_argv;
    /* `-v` / `--version` was seen among VELO's OWN options (before the script
     * path, or with no script path at all) — not part of the option spec,
     * since main.c's version banner is not stored config, just a thing to do
     * once parsing finishes. cli_parse sets this only while still scanning
     * velo's own flags: the same positional boundary that stops the option
     * loop keeps a script's OWN `-v` out of it. */
    bool show_version;
    /* Every option row also generates `<field>_given`: true when the option was
     * SET (by the environment or the command line) and the value stored, as
     * opposed to holding the spec's default. A malformed integer stores
     * nothing, so it does not read as given. */
} CliConfig;

/* Function prototypes */
void cli_init_defaults(CliConfig *config);
/* Parse defaults < environment < command line into `config`. Returns false if
 * any value fails its spec validation expression (diagnostic already emitted),
 * true otherwise. */
bool cli_parse(CliConfig *config, int argc, char *argv[]);

#endif /* VELO_CLI_H */
