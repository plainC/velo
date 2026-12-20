/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file cli_options.spec
 * @brief Single source of truth for every command-line option.
 *
 * This file is an X-macro table: it contains nothing but X(...) invocations.
 * Each consumer #defines X to expand one row into whatever it needs (a struct
 * field, a default assignment, a help line, a parse case) and then #undefs X.
 * Adding a new option means adding one row here and touching nothing else.
 * Each row also gets a generated `<field>_given` flag in CliConfig (set when
 * a value was stored, as opposed to the default).
 *
 * Row format:
 *   X(sopt, lopt, field, type, nargs, def, valid, help)
 *     sopt  - short option character, or '\0' for none
 *     lopt  - long option name (without the leading "--")
 *     field - CliConfig struct member name
 *     type  - option type token: BOOL, INT, STR, or LIST (repeatable: every
 *             occurrence appends a string, up to CLI_LIST_MAX)
 *     nargs - values the option consumes: 0 for a flag, 1 for a value option
 *     def   - default value
 *     valid - validation expression over the candidate value `v` (the option's
 *             C type); true accepts. Use the literal `true` for no constraint.
 *             This is the single source of truth for the option's bounds:
 *             cli_store() evaluates it after conversion and rejects an
 *             out-of-range value with a uniform diagnostic.
 *     help  - one-line description for --help
 *
 * Introducing a brand-new `type` token is the only change that requires editing
 * the consumers: add a CLI_CTYPE_<type> in cli.h and a CLI_TYPE_<type> arm to
 * cli_store() / cli_metavar() in cli.c.
 *
 * Each option is also settable through an environment variable, derived from
 * its `lopt` as VELO_<UPPER>, with '-' mapped to '_' (e.g. "log-level" ->
 * VELO_LOG_LEVEL). Precedence is defaults < environment < command line.
 * The exceptions (cli.c's cli_env_exempt) are "serve", since an inherited
 * VELO_SERVE would turn every run into a daemon, and every LIST option (a
 * repeatable one, each occurrence appended): an inherited VELO_PARAM would
 * change what a compile bakes in without showing on its command line.
 */

X('\0', "verbose", verbose, BOOL, 0, false, true,
  "Enable verbose logging (debug level)")
X('q', "quiet", quiet, BOOL, 0, false, true,
  "Log level warning (the default); wins over --log-level and "
  "VELO_LOG_LEVEL")
X('l', "log-level", log_level, STR, 1, "warning", true,
  "Logging level (debug/info/warning/error/critical/fatal); info shows the "
  "engine's notices")
X('f', "log-file", log_file, STR, 1, "stderr", true,
  "Log output target (path/stdout/stderr/syslog)")
X('\0', "syslog", syslog, BOOL, 0, false, true,
  "Redirect standard error and diagnostic output to syslog (POSIX only)")
X('\0', "stderr-to-syslog", stderr_to_syslog, BOOL, 0, false, true,
  "Alias for --syslog")
X('\0', "file-root", file_root, STR, 1, NULL, true,
  "Sandbox a .velo program's file surface (open/read/write, the 'with <file>' "
  "desugar) to this directory: a relative path resolves against it (never the "
  "process cwd) and an absolute path is refused (backlog #80). Unset = today's "
  "unrestricted behaviour. Kernel-enforced (openat2/RESOLVE_BENEATH) on Linux; "
  "path-checked elsewhere -- see docs/file-root.md")
X('c', "cores", num_cores, INT, 1, 4, v >= 1 && v <= VELO_CONFIG_MAX_SCHEDULERS,
  "Number of schedulers, one per OS thread (1-" VELO_STRINGIFY(
      VELO_CONFIG_MAX_SCHEDULERS) "). The shell, the server and a bare boot "
  "default to 4; a .velo program runs on ONE core unless this is given "
  "(gitea #447): then its `parallel for` children are placed across the "
  "cores (--why-pinned says what else is pinned); --debug/--dap force 1")
X('\0', "cpu-affinity", cpu_affinity, STR, 1, "off",
  v[0] == '\0' || velo_cpu_affinity_parse(v, NULL),
  "Bind each scheduler to one CPU, in a named order (Linux, Windows): 'off' "
  "binds nothing; 'compact' fills one L3 domain, physical cores before SMT "
  "siblings, then the next domain; 'spread' takes one thread per physical "
  "core across all domains, then SMT; a CPU list ('5,6,7,8', '5-8', "
  "'0-3,8') binds scheduler i to the i-th CPU, and a CPU that is not usable "
  "is fatal at boot. No policy wins everywhere; see docs/scheduling.md")
X('\0', "hash", hash_level, STR, 1, NULL,
  velo_hash_parse_level(v, &(velo_hash_level_t){VELO_HASH_PROCESS}),
  "How dicts and sets resist chosen colliding keys: 'fast' (no key, the "
  "same hashes in every run, unprotected), 'process' (one random key per "
  "process, the default) or 'container' (a key per dict and set as well). "
  "With --emit-exe it is the program's default, which VELO_HASH overrides "
  "when it runs; see docs/security-hashing.md")
X('\0', "profile", profile, STR, 1, NULL,
  velo_profile_parse(v, &(velo_profile_t){VELO_PROFILE_DEFAULT}),
  "The run profile, a named set of denial-of-service defaults: 'hardened', "
  "'default' or 'trusted'; a program reads it with sys.profile(). It sets "
  "the hash level ('container', 'process', 'fast'), which --hash and "
  "VELO_HASH override. With --emit-exe it is the program's default, which "
  "VELO_PROFILE overrides when it runs; see docs/profile-design.md")
X('\0', "macro-memory-mb", macro_memory_mb, INT, 1,
  VELO_CONFIG_MACRO_MEMORY_MB, v >= 0 && v <= 1048576,
  "The memory one macro run may hold at compile time, and the AST all of a "
  "compile's macros may produce, in MiB (0 = no limit); past it the "
  "compile fails instead of exhausting memory. Unset, "
  "the profile's: "
  VELO_STRINGIFY(VELO_CONFIG_MACRO_MEMORY_MB_HARDENED) " under 'hardened', "
  VELO_STRINGIFY(VELO_CONFIG_MACRO_MEMORY_MB) " under 'default', none under "
  "'trusted'")
X('\0', "hash-seed", hash_seed, STR, 1, NULL,
  velo_hash_parse_seed(v, &(uint64_t){0}),
  "Fix the hash key from a decimal seed in [0, 2^64) (else drawn from the "
  "OS): hash() values repeat across runs; for tests, never for a server. "
  "It fixes velo's own run (and a --test runner), never a built program")
X('\0', "extern-schedulers", extern_schedulers, INT, 1, 0,
  v >= 0 && v < VELO_CONFIG_MAX_SCHEDULERS,
  "DEDICATED schedulers for complex/never-returning externs, booted at the "
  "indices above --cores; excluded from work-stealing (0 = none; cores + "
  "externs <= " VELO_STRINGIFY(VELO_CONFIG_MAX_SCHEDULERS) ", checked at boot)")
X('\0', "mbox-capacity", mbox_capacity, INT, 1, VELO_CONFIG_MBOX_CAPACITY,
  v >= 2 && (v & (v - 1)) == 0, "Per-task mailbox ring capacity (power of two)")
X('\0', "shell", shell, BOOL, 0, false, true,
  "Start an interactive shell task attached to the engine")
X('\0', "serve", serve, BOOL, 0, false, true,
  "Run the velo daemon in the foreground: this user's runs, sent by "
  "'--attach', each in a process of its own (POSIX only; docs/daemon-design.md)"
  ". Never read from the environment: VELO_SERVE is ignored")
X('\0', "attach-caged", attach_caged, BOOL, 0, false, true,
  "With --attach: refuse (exit 125) a daemon whose runs have no memory cage, "
  "so a run that relies on the cage never runs without one")
X('\0', "serve-memory-mb", serve_memory_mb, INT, 1, 2048,
  v >= 16 && v <= 1048576,
  "With --serve: the memory cage each request runs in, in MiB (a cgroup "
  "v2 leaf on Linux, when the daemon runs in a scope of its own; the run's "
  "footprint on macOS). A run the cage kills exits 137")
X('\0', "serve-front-end-deadline-ms", serve_front_end_deadline_ms, INT, 1,
  60000, v >= 100 && v <= 86400000,
  "With --serve: how long a program process may front-end a program for "
  "the cache before it is killed, in ms (its requests then run uncached, "
  "as a direct run would)")
X('\0', "attach", attach, BOOL, 0, false, true,
  "Run the program (or the mode) in this user's daemon ('--serve') instead of "
  "here, with this process's cwd, environment and stdio; exit with its "
  "status, or 125 when no daemon answers. On Windows the run stays here")
X('\0', "plugin-dir", plugin_dir, STR, 1, NULL, true,
  "Directory to scan for loadable plugin modules")
X('\0', "shell-cmd", shell_cmd, STR, 1, NULL, true,
  "Run one shell line (pipes and redirects allowed); exit with its status")
X('\0', "new", new_dir, STR, 1, NULL, true,
  "Start a Velo application in this directory (created if absent; refused if "
  "not empty unless --force): main.velo, README.md, CMakeLists.txt, "
  ".gitignore, and CLAUDE.md / AGENTS.md, a short guide for an AI assistant. "
  "The --new options are never read from the environment")
X('\0', "template", template_name, STR, 1, "hello",
  v[0] != '\0',
  "With --new: the template (see --list-templates); default hello")
X('\0', "list-templates", list_templates, BOOL, 0, false, true,
  "Print the --new template names and exit")
X('\0', "force", force, BOOL, 0, false, true,
  "With --new: write into a directory that is not empty (same-named files are "
  "overwritten)")
X('\0', "emit-c", emit_c, BOOL, 0, false, true,
  "Emit C for a .velo program to stdout instead of running it")
X('\0', "emit-lib", emit_lib, BOOL, 0, false, true,
  "Emit a .velo module as a C LIBRARY: the C to stdout with no driver main, "
  "plus a header declaring one C function per '@export' task")
X('\0', "emit-lib-header", emit_lib_header, STR, 1, NULL, true,
  "With --emit-lib: where to write the generated header (default: <stem>.h "
  "beside the source)")
X('\0', "emit-module", emit_module, BOOL, 0, false, true,
  "Emit a .velo program as a velo MODULE to stdout: the same C --emit-c emits, "
  "plus a VELO_MODULE manifest whose factories mint 'main' and each "
  "@module_task (the module's name is the file's stem)")
X('\0', "emit-exe", emit_exe, BOOL, 0, false, true,
  "Build a .velo program into a native executable: its C, a real main (the "
  "program's arguments in, main's result as the exit status) and the runtime "
  "libraries of this velo's build tree, compiled and linked by the host C "
  "compiler ($VELO_CC, else $CC, else cc, or cl on an MSVC build; $CFLAGS and "
  "$LDFLAGS are added). With --print-result the executable prints main's "
  "result too. Never read from the environment")
X('o', "output", output, STR, 1, NULL, true,
  "With --emit-exe: the executable to write (default: the program's stem in "
  "the current directory, plus .exe on Windows). Never read from the "
  "environment")
X('\0', "dump-tokens", dump_tokens, BOOL, 0, false, true,
  "Dump a .velo program's token stream to stdout instead of running it")
X('\0', "why-not-native", why_not_native, BOOL, 0, false, true,
  "With --emit-c: trace every C-backend gate decline to stderr (which "
  "declaration, which rule, which source line)")
X('\0', "trace-gen", trace_gen, BOOL, 0, false, true,
  "Trace every generator instance (mint, yield, done/fail/fault, free) as "
  "`@g<inst>.<seq>:<ev>` lines on the print stream: running a .velo program, "
  "the VM writes them; with --emit-c, the emitted C does (gitea #568). "
  "VELO_GEN_TRACE=1 is the same switch")
X('\0', "outline", outline, STR, 1, NULL, true,
  "Print a module's declarations, a generated header: every signature, type "
  "and docstring, no bodies, each with its source line. <module> is a .velo "
  "path or a standard-library name. A module with errors still outlines as "
  "far as it parses. Runs nothing from the program. Exit 0, 3 when the module "
  "has errors, 1 when there is no such module (docs/compiler-queries.md)")
X('\0', "slice", slice, STR, 1, NULL, true,
  "Print one declaration, <module>.<name> or <module>.<Struct>.<name>: its "
  "source and the signatures of what it calls and constructs, from the "
  "checker's resolved names. Runs nothing from the program. Exit codes as "
  "--outline")
X('\0', "facts", facts, STR, 1, NULL, true,
  "Print what the compiler knows about a task or method, <module>.<name> or "
  "<module>.<Struct>.<name>, one line each: parks, fails, mutates, captures, "
  "placement, escapes, rewinds, native. Runs nothing from the program. Exit "
  "codes as --outline")
X('\0', "from", from, STR, 1, NULL, true,
  "With --facts: judge the declaration in the program of this module, which "
  "imports its module (a .velo path or a standard-library name), as that "
  "program's build does; without it a module with no main is judged alone")
X('\0', "uses", uses, STR, 1, NULL, true,
  "Print every site that names a declaration, <module>.<name> or "
  "<module>.<Struct>.<name>, across the modules --in names and the standard "
  "library: file:line:col, the enclosing declaration and the kind of use, "
  "from the checker's resolved names. Runs nothing from the program. Exit "
  "codes as --outline")
X('\0', "callers", callers, STR, 1, NULL, true,
  "As --uses, the calls and constructions only. A task, method or struct")
X('\0', "match", match, STR, 1, NULL, true,
  "Print every site a structural pattern matches across the standard library "
  "and the modules --in names. A pattern is velo source with holes: $x any "
  "expression, $_ unbound, $... the rest of a list; a block means somewhere "
  "inside. Names resolve through the checker. Exit codes as --outline")
X('\0', "in", scan_in, STR, 1, NULL, true,
  "With --uses, --callers or --match: the comma-separated files and directories to "
  "scan, default the current directory; a directory is walked for *.velo "
  "past hidden directories and build trees")
X('\0', "limit", limit, INT, 1, -1, v >= 0,
  "With --uses, --callers or --match: print at most this many rows and say "
  "how many are left; the header still counts them all")
X('\0', "count", count, BOOL, 0, false, true,
  "With --uses, --callers or --match: one row per module, its site count "
  "and how many of those are unresolved, not the sites")
X('\0', "json", json, BOOL, 0, false, true,
  "With a query (--outline, --slice, --facts, --uses, --callers, --match): "
  "the same answer as one JSON object")
X('\0', "why-pinned", why_pinned, BOOL, 0, false, true,
  "Type-check a .velo program and print, for every spawn site, whether the "
  "child may be placed on another core under --cores N (remote-safe) or runs "
  "on its spawner's (pinned, with the rule) -- a front-end-only report, "
  "independent of --emit-c (gitea #447)")
X('\0', "why-parallel", why_parallel, BOOL, 0, false, true,
  "Type-check a .velo program and print, for every list comprehension, whether "
  "it is eligible to run its elements on several cores or runs sequentially, "
  "with the first rule that refuses it -- a front-end-only report, "
  "independent of --emit-c; with --json one object per comprehension "
  "(gitea #2041)")
X('\0', "why-not-rewind", why_not_rewind, BOOL, 0, false, true,
  "Type-check a .velo program and print, for every loop iteration and "
  "generator-instance scope, whether a scoped-pool rewind is eligible or the "
  "first escape that refuses it (rule, declaration, line) -- a report, "
  "independent of --emit-c; a program that lowers natively is judged on the "
  "unit the C backend lowers (gitea #228)")
X('\0', "dump-cancel-plan", dump_cancel_plan, BOOL, 0, false, true,
  "Type-check a .velo program and print, for every task and method, each "
  "point a cancel can land at (position, kind) and the ordered cleanup owed "
  "there -- the defers, errdefers, Domain cancel-joins and sync-call "
  "cancel-joins -- a front-end-only "
  "report, independent of --emit-c (gitea #154)")
X('\0', "dump-exit-plan", dump_exit_plan, BOOL, 0, false, true,
  "Type-check a .velo program and print, for every task and method, each "
  "escape (return, fail, '!', break/continue, a Domain's fall-through; "
  "position, kind) and the ordered obligations it runs -- the defers, "
  "errdefers, Domain joins, generator frees and pool rewinds -- a "
  "front-end-only report, independent of --emit-c (gitea #563)")
X('\0', "dump-fault-plan", dump_fault_plan, BOOL, 0, false, true,
  "Type-check a .velo program and print, for every task and method, each "
  "statement, statement head and lambda with the source position a runtime "
  "fault raised under it is blamed on (THE POSITION RULE, read by both "
  "backends) -- a front-end-only report, independent of --emit-c (gitea "
  "#563 S5)")
X('\0', "dump-extern-plan", dump_extern_plan, BOOL, 0, false, true,
  "Type-check a .velo program and print, for every '@extern' function, "
  "each C argument slot (its ABI kind, the parameter it lowers, an "
  "Out[T]'s pointee, the struct it marshals) and the return -- THE "
  "RECORDED PLAN both backends marshal from -- a front-end-only report, "
  "independent of --emit-c (gitea #569 S2)")
X('\0', "dump-capture-plan", dump_capture_plan, BOOL, 0, false, true,
  "Type-check a .velo program and print, for every task and method holding "
  "a lambda, each lambda's captured locals (name and type, in closure "
  "order) -- THE CAPTURE SET both backends read -- a front-end-only report, "
  "independent of --emit-c (gitea #567 S0)")
X('\0', "dump-gen-plan", dump_gen_plan, BOOL, 0, false, true,
  "Type-check a .velo program and print, for every generator, each resume "
  "point (position, ordinal) and what is live across it -- the locals, the "
  "enclosing loops' cursors and delegation handles, the VM's hidden slots "
  "-- and, for every body, where each lazily-pulled instance lives on each "
  "backend -- a front-end-only report, independent of --emit-c (gitea "
  "#568 S1)")
X('\0', "dump-bytecode", dump_bytecode, BOOL, 0, false, true,
  "Compile a .velo program for the VM without running it and print every "
  "chunk: its constants and string literals, then one line per instruction "
  "(index, opcode, operand) with each source position where it starts -- "
  "deterministic text, so two compiles of one program can be diffed "
  "(gitea #563)")
X('\0', "decline-report", decline_report, STR, 1, NULL, true,
  "With --emit-c/--emit-lib/--emit-module: write every C-backend gate "
  "decline as one JSON object per line to this path (a stable 'rule' ID, the "
  "declaration, the source line, the gate site) -- machine-readable, "
  "independent of --why-not-native; see tools/decline_census.py (gitea #326)")
X('\0', "ast-roundtrip", ast_roundtrip, BOOL, 0, false, true,
  "Type-check the program, then round-trip every TASK_DECL (top-level and "
  "struct/enum methods) through the curated `ast` stdlib module's "
  "reflect/reify marshaller and report any structural mismatch to stderr, "
  "exiting nonzero on one -- a front-end-only check, independent of "
  "--emit-c (gitea #323 S2)")
X('\0', "ast-census", ast_census, STR, 1, NULL, true,
  "With --ast-roundtrip: write the per-AST-kind Opaque-reflection census "
  "(one 'KIND count' line per kind, sorted by kind) to this path -- "
  "tools/ast_census.sh's own input; see docs/lang/resolved-ast.md and "
  "ast_roundtrip.h for what 'Opaque' means here (gitea #323 S2)")
X('\0', "ast-census-impl", ast_census_impl, STR, 1, "velo", true,
  "With --ast-roundtrip: which implementation tallies the Opaque census -- "
  "'velo' "
  "(the default: src/velo/lang/passes/opaque_census.velo, compiled to C and "
  "linked in) or 'c' (the hand-written original); both must agree, see "
  "docs/lang/passes.md (gitea #351)")
X('\0', "ast-print-roundtrip", ast_print_roundtrip, BOOL, 0, false, true,
  "With --ast-roundtrip: ALSO print every round-tripped task via the `ast` "
  "module's own printer and re-parse/compare the result against the "
  "reified tree. Off by default (costs a second, throwaway compile); see "
  "tools/ast_print_roundtrip_smoke.sh's header for the full rationale "
  "(gitea #323 S2)")
X('\0', "link-libs", link_libs, BOOL, 0, false, true,
  "Print the linker flags the emitted C needs (one -l per '@extern' library "
  "ALIAS the program uses) and exit")
X('\0', "include-flags", include_flags, BOOL, 0, false, true,
  "Print the include flags the emitted C needs (an -isystem for each '@extern' "
  "ALIAS whose header this box has off the default path — probed, never "
  "guessed; -isystem because a third-party header's own warnings are not a "
  "message about the emitter) and exit")
X('\0', "xcore-selftest", xcore_selftest, BOOL, 0, false, true,
  "Boot a real 2-core cluster and prove one cross-core message delivery "
  "(prints 'xcore selftest: ok')")
X('\0', "test", test, BOOL, 0, false, true,
  "Run the @test tasks of the given .velo files and directories (a file "
  "also runs its x_test.velo; no path: the current directory), each in its "
  "own isolating Domain, in virtual time; each broken @facts contract of "
  "those modules is a failing row <module>.<task> @facts (not under --only "
  "or --list); exit 0 when all "
  "pass. With --json: one object per test and a summary "
  "(docs/testing-dream.md)")
X('\0', "virtual-time", virtual_time, BOOL, 0, false, true,
  "Run the .velo program in virtual time: when every task waits, the clock "
  "jumps to the next timer deadline, so a sleep, a timeout or a Domain "
  "deadline costs no real time and every run reads the same clocks, starting "
  "at 2000-01-01T00:00:00Z; runs one core (--cores N ignored). A native "
  "binary reads VELO_VIRTUAL_TIME (docs/timer-subsystem.md)")
X('\0', "only", only, STR, 1, NULL, true,
  "With --test: run only the tests whose name (module.task, or task) "
  "matches this glob (* and ?)")
X('\0', "list", list_tests, BOOL, 0, false, true,
  "With --test: print the selected tests' names and exit, running none")
X('\0', "native", native, BOOL, 0, false, true,
  "With --test: run the tests natively (the runner is built as --emit-exe "
  "would build it); a test the C backend declines is reported as declined, "
  "with its --why-not-native line")
X('\0', "both", both, BOOL, 0, false, true,
  "With --test: run the tests on the VM and natively and compare them; a "
  "test whose verdict or failure differs is reported as diverged and fails "
  "the run")
X('\0', "check", check, BOOL, 0, false, true,
  "With --emit-c: also compile the emitted C (syntax-only) and fail if it does "
  "not compile; compiler from $CC, flags from tools/codegen_parity.cflags "
  "($VELO_CHECK_CFLAGS_FILE / $VELO_CHECK_INCLUDE override; an unreachable "
  "path is an error, never a laxer check; POSIX only)")
X('\0', "quiet-result", quiet_result, BOOL, 0, false, true,
  "Deprecated compatibility alias, now a no-op: not printing a .velo "
  "program's result is the default (gitea #271). See --print-result")
X('\0', "print-result", print_result, BOOL, 0, false, true,
  "Print a .velo program's result as the last stdout line (the pre-#271 "
  "default) -- for interactive/testing use, not general scripting. The "
  "process exit status is always main's result (int/bool masked to "
  "0-255, else 0) whether or not this is given")
X('\0', "param", param, LIST, 1, ((cli_list_t){0}), true,
  "Set a .velo program's compile-time parameter, name=value: the program's "
  "`const N: int = @param(\"n\", 1000)` takes the value in place of its "
  "default. Repeatable, once per name. The value must be exactly one literal "
  "of the const's type (int, float, bool: True/False); a str takes the text "
  "as it is. An unknown name is an error. Never read from the environment")
X('\0', "warnings-as-errors", warnings_as_errors, BOOL, 0, false, true,
  "Reject a .velo program that raises any compile-time warning")
X('\0', "notes-as-errors", notes_as_errors, BOOL, 0, false, true,
  "Reject a .velo program that raises any compile-time note (lint)")
X('\0', "shutdown-deadline-ms", shutdown_deadline_ms, INT, 1, 0, v >= 0,
  "Bound a task's cleanup WAIT in ms (0 = unbounded); on expiry the wait is "
  "abandoned with a warning")
X('\0', "ptrie-reserve-gb", ptrie_reserve_gb, INT, 1, 0,
  v >= 0 && v <= 4096,
  "Reserve this many GiB of address space for every shared collection's "
  "trie nodes at start, in one range (0, the default: reserve 64 MiB at a "
  "time as they grow). Address space only; memory is committed as nodes "
  "are written either way. A compiled app reads VELO_PTRIE_RESERVE_GB "
  "(docs/ptrie/README.md)")
X('\0', "debug", debug, BOOL, 0, false, true,
  "Run a .velo program under the interactive debugger: a 'dbg> ' prompt comes "
  "up before the program starts (set breakpoints there, then 'continue'), and "
  "again at every stop. 'help' lists the verbs. Reads stdin, so a piped "
  "session scripts it; VM backend only")
X('\0', "dap", dap, BOOL, 0, false, true,
  "Run a .velo program as a Debug Adapter Protocol server (gitea #50, D3): "
  "speak DAP over stdio (stdin/stdout, Content-Length framing) so an IDE can "
  "drive the same debugger '--debug' exposes. stdout is reserved for the "
  "protocol; logs and the program's own output go to stderr. Launch-only, VM "
  "backend only, POSIX only")
