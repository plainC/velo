/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file regex.h
 * @brief Thompson/Pike NFA regular-expression engine.
 *
 * The engine has two halves:
 *
 * 1. **Compilation** — @ref velo_regex_compile turns a pattern string into a
 *    compact, position-independent bytecode program (@ref velo_regex_t). This
 *    is a synchronous, allocating step (a @c create per the project's naming
 *    policy); release the result with @ref velo_regex_destroy.
 *
 * 2. **Matching** — @ref velo_regex_task_t is a Velo coroutine task (it embeds
 *    @ref velo_task_header_t as its first member). It streams the subject text
 *    byte-by-byte out of the task mailbox, advancing a Pike VM thread set, and
 *    yields whenever the mailbox runs dry — mirroring the streaming JSON parser
 *    in @ref json.h. A compiled program is shared/immutable and may drive many
 *    matcher tasks concurrently.
 *
 * ### Supported syntax
 * - Literals, `.` (any byte), escapes `\d \D \w \W \s \S`, the literal escapes
 *   `\n \r \f \t`, hex byte escapes `\xNN`, plus `\<x>` for any other byte (so
 *   `\.`, `\+`, `\(` etc. match that byte literally). `\xNN` plus byte ranges
 *   like `[\x80-\xff]` let rules admit raw UTF-8 bytes (e.g. for identifiers).
 * - Character classes `[abc]`, `[^abc]`, ranges `[a-z]`, and the class
 *   shorthands `[\d\w\s …]` (predicate escapes inside a class).
 * - Grouping `( … )` with capture, non-capturing groups `(?: … )`, alternation
 *   `a|b`, the postfix quantifiers `?`, `*`, `+`, and bounded repetition `{n}`,
 *   `{n,}`, `{n,m}`, `{,m}`, `{,}` (a missing min is 0). A quantifier with
 *   nothing to repeat (at the start of a pattern, group or alternative, or
 *   after `^ $ \b \B (?i)`) is refused, as in Python's `re`. Groups nest
 *   at most 250 deep (PCRE2's limit): the `(` that opens one more is refused,
 *   "groups nested too deep".
 * - Zero-width anchors `^` (start), `$` (end), `\b` / `\B` (word boundary).
 * - A leading `(?i)` makes the whole pattern case-insensitive (ASCII).
 *
 * Matching is **anchored at the start** of the subject: the pattern must match
 * beginning at the first byte (it need not consume the whole input). Capture
 * group 0 is the whole match; groups 1.. are the parenthesised sub-expressions.
 *
 * Alternation and the quantifiers compose and nest (groups up to that
 * limit): `a|b|c`, `(ab|cd)+`, `a|(bc)` all work. The matcher runs in linear
 * time: a per-instruction dedup keeps the live thread set bounded by the
 * program size, so even pathological patterns like `(a*)*` stay cheap.
 *
 * The result reported is the **leftmost-longest** match (maximal munch). Lazy
 * quantifiers (`*?`, `+?`, `??`) are accepted for source compatibility but,
 * under longest-match semantics, select the same match as their greedy forms.
 *
 * ### Three ways to run a pattern
 * - @ref velo_regex_matcher_run — the streaming coroutine task (below): feeds
 * on the mailbox, yields for more input. Best for incremental network input.
 * - @ref velo_regex_exec — a one-shot, **non-destructive** match against an
 *   in-memory buffer that reports the match length and captures. Best when the
 *   whole subject is already in memory.
 * - @ref velo_regex_scan / @ref velo_regex_scanner_t — a multi-rule **scanner**
 *   (lexer): compile many `(pattern, token)` rules into one automaton and, at a
 *   given offset, return the longest match's token and length, ties broken by
 *   rule order. This is the building block for a tokenizer.
 *
 * ### Captures
 * Each NFA thread carries its own capture row (the classic Pike-VM design),
 * so the captures reported are those of the winning
 * leftmost-longest match's own path. A group inside a quantifier — `*`, `+`,
 * `?` or bounded `{n,m}` alike — reports its **last iteration** within that
 * match (`(ab)+` on `"ababab"` → group 1 = `[4,6)`), and a group that did not
 * take part in the match is not @c valid. As in Perl/Python a nested group
 * keeps its value from an earlier iteration when a later one skips it
 * (`((a)|b)+` on `"ab"` → group 2 = `[0,1)`). When several paths produce the
 * same longest match, the captures are those of the highest-priority one
 * (greedy before lazy, left alternative before right) — the path a
 * backtracking engine takes, so wherever the leftmost-longest match and
 * Python's leftmost-first match coincide, the spans agree with Python's `re`.
 * One documented difference: an EXTRA iteration of an unbounded loop (any
 * `*` iteration, a `+` iteration after the first, a `{n,}` one after the
 * n-th) that matches the EMPTY string is not counted — the VM's per-step
 * dedup ends the loop there. So `(a*)*` leaves group 1 unset on `"b"` and
 * reports `[0,2)` on `"aa"`, where Python reports `[0,0)` and `[2,2)` (its
 * extra empty iteration); bounded copies of a GREEDY operand (`(a*){0,3}`)
 * and a `+`'s first iteration count empty matches exactly as Python does.
 * The same Python rule (no further iteration after an empty one) shows in a
 * bounded `{n,m}` whose operand can match empty AND prefers to (lazy, or an
 * empty-first alternative): there an empty replica may precede a non-empty
 * one, so `(?:(c??){0,2}[ab])` on `"ca"` gives group 1 = `[0,1)` where Python
 * gives `[1,1)`. The overall span differs from Python's for the same reason
 * (the engine is leftmost-LONGEST, not leftmost-first): `(|a){2}`, `(a*?){2}`
 * and `(a+?){0,2}?` on `"aa"` match `[0,2)` here, where Python's search stops
 * at the empty `[0,0)` its first path takes.
 *
 * The per-thread rows cost nothing unless captures are asked for and the
 * program has a group beyond group 0 (the boolean wrappers, the scanner and a
 * group-0-only program never touch them). The streaming matcher takes them
 * only when its caller supplies rows (@ref velo_regex_task_set_capture_rows);
 * without them it keeps a shared, last-writer-wins capture set that is exact
 * only for group 0 and non-quantified groups.
 *
 * ### Known limitations
 * - Matching is **byte-oriented**: `.`, classes and ranges operate on bytes,
 *   not UTF-8 codepoints (a multi-byte character is a sequence of bytes).
 * - `(?i)` folds ASCII case only.
 *
 * ### Streaming contract
 * The matcher treats a @c '\0' byte in the stream as end-of-text (the classic
 * NUL-terminated-string convention). Feed the subject — including its
 * terminating @c '\0' — into the mailbox; the matcher consumes the NUL, runs
 * the final NFA step, and returns @ref VELO_TASK_STATUS_SUCCESS (a match was
 * found) or @ref VELO_TASK_STATUS_FAILURE (no match). It returns
 * @ref VELO_TASK_STATUS_YIELD whenever it needs more input, and also after
 * consuming @ref VELO_CONFIG_REGEX_STEP_BUDGET bytes in a single slice (even if
 * more input is buffered) so it never monopolises the core — it resumes exactly
 * where it left off on the next slice.
 *
 * ### Captures and chunked input
 * Because input chunks are consumed (and freed) as they are read, captures are
 * reported as **byte offsets** into the overall subject stream rather than
 * pointers — see @ref velo_regex_capture_t. Exact per-thread captures across
 * chunk boundaries need caller-owned rows (see "Captures" above); without
 * them the capture set is shared across NFA threads (last-writer-wins).
 *
 * ### Usage
 * @code
 * velo_regex_t *prog = NULL;
 * velo_regex_compile("(\\d+)\\.(\\d+)", 12, 1, &prog);
 *
 * velo_regex_thread_t clist[VELO_CONFIG_REGEX_MAX_THREADS];
 * velo_regex_thread_t nlist[VELO_CONFIG_REGEX_MAX_THREADS];
 * velo_regex_task_t task = {0};
 * velo_regex_task_init(&task, prog, clist, nlist,
 *                      VELO_CONFIG_REGEX_MAX_THREADS);
 * velo_task_mailbox_init(&task.header.mailbox); // messaging tier owns the mbox
 * // … deliver "11.2\0" to the mailbox, then drive task.header.base.run_fn …
 *
 * velo_regex_destroy(prog);
 * @endcode
 */
#ifndef VELO_REGEX_H
#define VELO_REGEX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/config.h"
#include "velo/types.h"

/**
 * @enum velo_regex_op_t
 * @brief Bytecode opcodes for the compiled regex program.
 *
 * Jump-style operands (@c x, @c y in @ref velo_regex_instr_t) are stored as
 * instruction indices into the program, making a compiled program fully
 * position-independent.
 */
typedef enum {
    VELO_RE_CHAR, /**< Match the literal byte in @c ch (state-aware in classes).
                   */
    VELO_RE_ANY,  /**< @c . — match any byte.  */
    VELO_RE_RANGE, /**< Inside a class: match @c ch..ch2 inclusive. */
    VELO_RE_DIGIT, /**< @c \\d — @c isdigit.                               */
    VELO_RE_NON_DIGIT, /**< @c \\D — not @c isdigit. */
    VELO_RE_WORD,     /**< @c \\w — @c isalnum or @c '_'.                     */
    VELO_RE_NON_WORD, /**< @c \\W — not (@c isalnum or @c '_').               */
    VELO_RE_SPACE,    /**< @c \\s — @c isspace.                               */
    VELO_RE_NON_SPACE,             /**< @c \\S — not @c isspace.             */
    VELO_RE_CLASS_BEGIN_INCLUSIVE, /**< @c [  ; @c x = index past the class. */
    VELO_RE_CLASS_BEGIN_EXCLUSIVE, /**< @c [^ ; @c x = index past the class. */
    VELO_RE_CLASS_END, /**< @c ] marker; never executed.           */
    VELO_RE_MATCH, /**< Accept; @c ch carries the caller's token type.     */
    VELO_RE_JUMP, /**< Unconditional goto @c x.                               */
    VELO_RE_SPLIT,       /**< Fork to @c x (preferred) and @c y.       */
    VELO_RE_GROUP_START, /**< @c ( ; @c ch = capture group index.             */
    VELO_RE_GROUP_END,   /**< @c ) ; @c ch = capture group index.             */
    VELO_RE_BOL,         /**< @c ^ ; zero-width, asserts start of input.      */
    VELO_RE_EOL,         /**< @c $ ; zero-width, asserts end of input.        */
    VELO_RE_WORD_BOUNDARY,     /**< @c \\b ; zero-width word boundary.        */
    VELO_RE_NOT_WORD_BOUNDARY, /**< @c \\B ; zero-width non-boundary.         */
} velo_regex_op_t;

/**
 * @struct velo_regex_instr_t
 * @brief A single compiled regex instruction.
 */
typedef struct {
    uint8_t opcode; /**< One of @ref velo_regex_op_t. */
    int32_t ch;  /**< Literal byte / range low / group index / match token.   */
    int32_t ch2; /**< Range high (for @ref VELO_RE_RANGE). */
    int32_t x;   /**< Primary jump target, or class-end index.                */
    int32_t y;   /**< Secondary jump target (for @ref VELO_RE_SPLIT).         */
} velo_regex_instr_t;

/**
 * @struct velo_regex_t
 * @brief A compiled regex program. Immutable once built; safe to share.
 */
typedef struct {
    size_t size; /**< Number of instructions in @c code.          */
    velo_regex_instr_t *code; /**< Owned bytecode array of @c size elements. */
    bool icase;  /**< Case-insensitive matching (set by a leading @c (?i)). */
    int ngroups; /**< Capture-group count INCLUDING the implicit whole-match
                    group 0 (so `ngroups - 1` capturing groups). */
} velo_regex_t;

/**
 * @struct velo_regex_capture_t
 * @brief A captured sub-match expressed as byte offsets into the subject.
 *
 * @c start and @c end are offsets from the first byte fed to the matcher.
 * The matched span is the half-open range @c [start, end).
 */
typedef struct {
    size_t start; /**< Offset of the first captured byte. */
    size_t end; /**< Offset one past the last captured byte.                 */
    bool valid; /**< True once the group has been fully captured.            */
} velo_regex_capture_t;

/**
 * @struct velo_regex_thread_t
 * @brief One live NFA thread in the Pike VM work lists.
 *
 * Pure indices/state — no pointers into input — so threads survive across
 * coroutine yields and chunk boundaries.
 */
typedef struct {
    int32_t pc;    /**< Program counter (instruction index).               */
    int32_t state; /**< Matching state (normal / inside char class).       */
    int32_t class_end; /**< Index to resume at once a char class matches. */
} velo_regex_thread_t;

/**
 * @struct velo_regex_task_t
 * @brief Streaming regex matcher coroutine task.
 *
 * Embeds @ref velo_messaging_task_header_t first (for @c VELO_CONTAINER_OF
 * recovery; the messaging tier supplies the subject-byte mailbox). The
 * two work-list buffers (@c clist / @c nlist) are caller-owned; point them at
 * arrays of @c list_capacity elements before the first run (see
 * @ref velo_regex_task_init).
 */
typedef struct {
    velo_messaging_task_header_t header; /**< Messaging task header (carries the
                                            mailbox) — must be first. */

    const velo_regex_t *program; /**< Compiled program being matched. */

    size_t current_env_offset; /**< Read cursor within the current envelope. */
    size_t input_pos; /**< Running byte offset across the stream.     */

    bool started; /**< Whether the initial thread has been seeded.      */
    bool matched; /**< Whether a @ref VELO_RE_MATCH has been reached.   */
    int32_t match_token; /**< Token type recorded at the accepting state. */
    size_t match_end;    /**< Offset of the longest match end so far.     */
    int prev_byte;       /**< Last consumed byte (-1 at start); for \b/\B.  */

    velo_regex_thread_t *clist; /**< Current work list (caller-owned). */
    velo_regex_thread_t *nlist; /**< Next-position work list (caller-owned). */
    size_t list_capacity; /**< Capacity of each work-list buffer.        */
    size_t clist_len;     /**< Live thread count in @c clist.            */
    size_t nlist_len;     /**< Live thread count in @c nlist.            */

    /** Optional per-thread capture rows parallel to @c clist / @c nlist
     *  (caller-owned, NULL = shared captures); see
     *  @ref velo_regex_task_set_capture_rows. */
    size_t *clist_caps;
    size_t *nlist_caps; /**< Rows parallel to @c nlist (see clist_caps). */

    /** Capture groups; index 0 is the whole match. */
    velo_regex_capture_t submatch[VELO_CONFIG_REGEX_MAX_GROUPS];
} velo_regex_task_t;

/**
 * @brief Compiles a pattern string into a bytecode program.
 *
 * Allocates and returns a new @ref velo_regex_t via @p out_program. The caller
 * owns the result and must release it with @ref velo_regex_destroy.
 *
 * @param pattern     Pattern bytes (need not be NUL-terminated).
 * @param length      Number of bytes in @p pattern.
 * @param token_type  Arbitrary value reported back via the @ref VELO_RE_MATCH
 *                    instruction / @ref velo_regex_task_t::match_token on a
 *                    successful match. Use it to tag which pattern matched in a
 *                    multi-pattern lexer.
 * @param out_program Receives the newly allocated program on success; set to
 *                    @c NULL on failure.
 * @return @ref VELO_SUCCESS, or an error code
 *         (@ref VELO_ERROR_INVALID_ARGUMENT, @ref VELO_ERROR_OUT_OF_MEMORY,
 *         @ref VELO_ERROR_REGEX_SYNTAX, @ref VELO_ERROR_REGEX_TOO_MANY_GROUPS,
 *         @ref VELO_ERROR_REGEX_PROGRAM_FULL when the program would pass
 *         @ref VELO_CONFIG_REGEX_MAX_PROGRAM instructions: refused before a
 *         counted bound is expanded, so the refusal allocates nothing big).
 */
velo_error_code_t velo_regex_compile(const char *pattern, size_t length,
                                     int token_type,
                                     velo_regex_t **out_program);

/**
 * @brief @ref velo_regex_compile with its own program cap: @p max_program
 *        instructions, or @ref VELO_CONFIG_REGEX_MAX_PROGRAM when 0 or less.
 */
velo_error_code_t velo_regex_compile_limited(const char *pattern, size_t length,
                                             int token_type,
                                             int64_t max_program,
                                             velo_regex_t **out_program);

/**
 * @struct velo_regex_syntax_error_t
 * @brief Where and why a pattern does not compile (@ref velo_regex_check).
 */
typedef struct {
    size_t offset;    /**< Byte offset into the pattern, at most its length. */
    const char *rule; /**< Static text naming the broken rule. */
} velo_regex_syntax_error_t;

/**
 * @brief Compiles @p pattern only to judge it: @ref VELO_SUCCESS, or the
 *        error @ref velo_regex_compile would return with @p out_error naming
 *        the byte offset and rule (an out-of-memory failure names offset 0).
 * @return @ref VELO_ERROR_INVALID_ARGUMENT when an argument is NULL.
 */
velo_error_code_t velo_regex_check(const char *pattern, size_t length,
                                   velo_regex_syntax_error_t *out_error);

/** @brief @ref velo_regex_check under @ref velo_regex_compile_limited's
 *         @p max_program. */
velo_error_code_t
velo_regex_check_limited(const char *pattern, size_t length,
                         int64_t max_program,
                         velo_regex_syntax_error_t *out_error);

/**
 * @brief Releases a compiled program. NULL-safe.
 * @param program Program returned by @ref velo_regex_compile, or @c NULL.
 */
void velo_regex_destroy(velo_regex_t *program);

/**
 * @brief Prints a human-readable disassembly of a program to stdout.
 * @param program Program to dump. No-op if @c NULL.
 */
void velo_regex_print(const velo_regex_t *program);

/**
 * @brief Initialises a matcher task in place (no allocation).
 *
 * Binds @p program and the caller-owned work-list buffers, clears all capture
 * and streaming state, wires @c header.base.run_fn to
 * @ref velo_regex_matcher_run, and stamps the messaging tier
 * (@ref VELO_TASK_TIER_MESSAGING) so the matcher is a valid @ref velo_task_send
 * target. It does NOT allocate the mailbox: the caller MUST call
 * @ref velo_task_mailbox_init on @c task.header.mailbox before delivering input
 * (a messaging-tier task with an uninitialised mailbox would fault on
 * delivery). Reference counting and task type are likewise left to the caller
 * if the task is to be scheduled (set them on @c task.header.base).
 *
 * @param task     Matcher task to initialise. No-op if @c NULL.
 * @param program  Compiled program to match against.
 * @param clist    Buffer of @p capacity threads for the current work list.
 * @param nlist    Buffer of @p capacity threads for the next work list.
 * @param capacity Number of elements in each of @p clist and @p nlist.
 */
void velo_regex_task_init(velo_regex_task_t *task, const velo_regex_t *program,
                          velo_regex_thread_t *clist,
                          velo_regex_thread_t *nlist, size_t capacity);

/**
 * @brief Capture-row width a streaming caller sizes its rows by: the number of
 *        @c size_t slots one thread's captures take for @p program (two per
 *        group, group 0 included), or 0 when the program has no capturing
 *        group beyond group 0 — such a program needs no rows (group 0 is exact
 *        without them). 0 for @c NULL.
 */
size_t velo_regex_capture_row_slots(const velo_regex_t *program);

/**
 * @brief Opts a streaming matcher into EXACT per-thread captures.
 *
 * Without rows the streaming matcher keeps the legacy shared capture set
 * (last-writer-wins across NFA threads): exact for group 0, imprecise for a
 * group inside a quantifier. With them, every NFA thread carries its own
 * capture row and @c submatch reports the winning match's own spans — a
 * quantified group its LAST iteration, as @ref velo_regex_exec does.
 *
 * The rows are caller-owned for the same reason the work lists are: they hold
 * thread state that must survive the matcher's yields. Each array must hold
 * @c capacity × @ref velo_regex_capture_row_slots elements (the capacity
 * passed to @ref velo_regex_task_init); their contents need no
 * initialisation. Call after @ref velo_regex_task_init and before the first
 * run; @ref velo_regex_task_init resets both to @c NULL. Passing @c NULL (or a
 * program whose row width is 0) keeps the shared mode. No-op if @p task is
 * @c NULL.
 *
 * @param task       Matcher task, already initialised.
 * @param clist_caps Rows for the current work list, or @c NULL.
 * @param nlist_caps Rows for the next work list, or @c NULL.
 */
void velo_regex_task_set_capture_rows(velo_regex_task_t *task,
                                      size_t *clist_caps, size_t *nlist_caps);

/**
 * @brief Coroutine entry point for the streaming regex matcher.
 *
 * Conforms to the @c run_fn signature. Consumes subject bytes from the task
 * mailbox and returns:
 * - @ref VELO_TASK_STATUS_YIELD  — needs more input; reschedule.
 * - @ref VELO_TASK_STATUS_SUCCESS — a match was found (see @c submatch).
 * - @ref VELO_TASK_STATUS_FAILURE — no match, or a resource limit was hit;
 *   @c velo_task_exception holds the details.
 *
 * @param self Base task header (concrete type @ref velo_regex_task_t).
 * @return Execution status for the scheduler.
 */
velo_task_status_t velo_regex_matcher_run(struct velo_task_header *self);

/* ========================================================================== */
/* Non-streaming buffer match                                                 */
/* ========================================================================== */

/**
 * @struct velo_regex_match_t
 * @brief Result of a one-shot buffer match (@ref velo_regex_exec).
 */
typedef struct {
    bool matched;  /**< Whether the pattern matched at the start.            */
    size_t length; /**< Length in bytes of the (longest) match.             */
    int token;     /**< Token type carried by the program's MATCH.          */
    /** Capture groups; index 0 is the whole match. Offsets are relative to
     *  the start of @p text passed to @ref velo_regex_exec. */
    velo_regex_capture_t submatch[VELO_CONFIG_REGEX_MAX_GROUPS];
} velo_regex_match_t;

/**
 * @brief Matches a compiled program against an in-memory buffer (anchored at
 *        the start), without consuming or modifying the buffer.
 *
 * Reports the leftmost-longest match, with per-thread captures (see
 * "Captures" above). The buffer need not be NUL-terminated; @p len bounds the
 * subject. Work lists live on the stack, so the call is reentrant; it
 * allocates only for a program over @ref VELO_CONFIG_REGEX_MAX_INSTR
 * instructions or one whose capture rows outgrow a small stack buffer (a
 * large program with several groups), and frees before returning.
 *
 * @param program Compiled program from @ref velo_regex_compile.
 * @param text    Subject bytes (not modified).
 * @param len     Number of bytes in @p text.
 * @param out     Receives the match result.
 * @return @ref VELO_SUCCESS (inspect @c out->matched), or
 *         @ref VELO_ERROR_INVALID_ARGUMENT /
 *         @ref VELO_ERROR_REGEX_TOO_MANY_THREADS.
 */
velo_error_code_t velo_regex_exec(const velo_regex_t *program, const char *text,
                                  size_t len, velo_regex_match_t *out);

/* ========================================================================== */
/* One-call boolean wrappers (for the `regex` standard-library module) */
/* ========================================================================== */
/*
 * Scalar-in, scalar-out helpers so the stdlib `regex` module can bind them
 * through @extern with no opaque handle crossing the boundary: they take
 * NUL-terminated pattern/subject strings (velo passes a `str` as `const char
 * *`) and return 0/1. The return is @c int64_t, not @c bool, because @extern's
 * boundary types are `int`/fixed-width/`f32`/`f64`/`str` — there is no `bool`,
 * so the module binds these as `-> int` and wraps the result to a velo `bool`
 * (the same shape `math.floor` uses). Each compiles the pattern, matches, and
 * frees. Any failure is reported as 0 (no match), never a fault or an
 * exception: a pattern that does not compile, AND an exec-time engine limit
 * (@ref VELO_ERROR_REGEX_TOO_MANY_THREADS on a pathological pattern) both yield
 * 0 — so a 0 means "did not match OR could not be evaluated", not a definitive
 * no-match. `search` is UNANCHORED (it matches at any offset) while `match` /
 * `fullmatch` anchor at the start; a compiled-program object across the
 * boundary (and captures) waits for a later slice — these predicates need
 * neither.
 */

/** 1 if @p pattern matches ANYWHERE in @p text, else 0 (Python `re.search`). */
int64_t velo_regex_search(const char *pattern, const char *text);

/** 1 if @p pattern matches at the START of @p text, else 0 (Python `re.match`).
 */
int64_t velo_regex_match(const char *pattern, const char *text);

/** 1 if @p pattern matches the WHOLE of @p text, else 0 (`re.fullmatch`). */
int64_t velo_regex_fullmatch(const char *pattern, const char *text);

/** Number of CAPTURING groups in @p pattern (excluding the whole-match group
 * 0), or 0 if it does not compile. Lets a caller iterate `group(…, 1..count)`.
 */
int64_t velo_regex_group_count(const char *pattern);

/** @ref velo_regex_group_count compiling under
 * @ref velo_regex_compile_limited's @p max_program. */
int64_t velo_regex_group_count_limited(const char *pattern,
                                       int64_t max_program);

/**
 * The ANCHORED capture group @p n of @p pattern over @p text (Python
 * `re.match(pattern, text).group(n)`): group 0 is the whole match, 1..N the
 * parenthesised groups. Returns the group's substring, or "" when the pattern
 * does not match at the start, @p n is out of range, or the group did not
 * participate. The result is a per-thread buffer released on the next call on
 * the same thread — the caller copies it before its next regex call and frees
 * nothing. (A search/unanchored variant is a later slice.)
 */
const char *velo_regex_group(const char *pattern, const char *text, int64_t n);

/**
 * Like @ref velo_regex_group but UNANCHORED (Python
 * `re.search(pattern, text).group(n)`): the LEFTMOST match anywhere in @p text.
 * `^` still anchors to the true start and `\b` sees real left context (the scan
 * runs over each suffix with a seeded position/prev-byte, not a fresh buffer).
 * Same "" contract and per-thread buffer as @ref velo_regex_group. O(n·m).
 */
const char *velo_regex_search_group(const char *pattern, const char *text,
                                    int64_t n);

/**
 * The byte span of capture group @p n in the LEFTMOST match of @p pattern
 * anywhere in @p text (Python `re.search(pattern, text).span(n)`; group 0 is
 * the whole match). Writes [start, end) to @p start / @p end and returns 1, or
 * writes (-1, -1) and returns 0 when the pattern does not compile or match,
 * @p n is out of range, or the group did not participate. One search per call.
 * Same `^` / `\b` context as @ref velo_regex_search_group.
 */
int64_t velo_regex_search_span(const char *pattern, const char *text, int64_t n,
                               int64_t *start, int64_t *end);

/**
 * Like @ref velo_regex_search_span but the search starts at byte @p from of
 * @p text: the leftmost match that begins at or after it. The offsets written
 * are into the whole @p text, and `^` and `\b` see the bytes before @p from
 * (the text is not sliced). (-1, -1) and 0 when @p from is negative or past
 * the end. O(n·m), no copy of the text.
 */
int64_t velo_regex_search_span_from(const char *pattern, const char *text,
                                    int64_t from, int64_t n, int64_t *start,
                                    int64_t *end);

/**
 * Every group's span of the leftmost match that begins at byte @p from or
 * later, from one search: group g's [start, end) goes to @p spans[2g] and
 * @p spans[2g + 1], or (-1, -1) when it did not take part. Returns the number
 * of groups written (group 0 included; at most @p cap / 2), or 0 when there is
 * no such match, the pattern does not compile or @p from is outside the text.
 * Offsets and context as @ref velo_regex_search_span_from.
 */
int64_t velo_regex_search_spans_from(const char *pattern, const char *text,
                                     int64_t from, int64_t *spans, size_t cap);

/** What @ref velo_regex_run asks. */
typedef enum velo_regex_run_mode {
    VELO_REGEX_RUN_SEARCH,  /**< a match anywhere (no spans written). */
    VELO_REGEX_RUN_MATCH,   /**< a match at offset 0, its spans. */
    VELO_REGEX_RUN_FULL,    /**< a match spanning all of the text, its spans. */
    VELO_REGEX_RUN_LEFTMOST /**< the leftmost match at byte @p from or later,
                                 its spans (offsets into the whole text). */
} velo_regex_run_mode_t;

/**
 * One budgeted match of @p pattern over @p text, the engine the `regex` module
 * runs on: compiled under @p max_program instructions (0: the default), and
 * stopped once it has spent its budget: @p max_steps thread-steps (0:
 * @ref VELO_CONFIG_REGEX_MAX_STEPS) plus
 * @ref VELO_CONFIG_REGEX_STEPS_PER_BYTE per byte of @p text (see
 * @ref velo_regex_run_budget; a NEGATIVE @p max_steps is a budget of exactly
 * its magnitude, no per-byte addition, for a caller that carries one budget
 * over several runs: @ref velo_regex_run_left_n). A byte costs the
 * threads it expands, epsilon closure included, plus one, and each run over
 * the text the program's size; a LEFTMOST search spends one budget across
 * its passes (a `.*`-wrapped pass to the earliest end of a match, then a
 * start scan no later than that end).
 * On a match @p out_groups is the number of groups whose spans went to
 * @p spans as for @ref velo_regex_search_spans_from (1 for SEARCH, which
 * writes none), else 0. A @p from other than 0 matches nothing but in
 * LEFTMOST. The pattern is compiled first, so one that does not compile is
 * @ref VELO_ERROR_REGEX_SYNTAX whatever @p from is.
 * @return @ref VELO_SUCCESS (matched or not), @ref VELO_ERROR_REGEX_SYNTAX
 *         when the pattern does not compile under the cap (or memory ran out:
 *         @ref velo_regex_check_limited tells which),
 *         @ref VELO_ERROR_REGEX_STEP_BUDGET, @ref VELO_ERROR_OUT_OF_MEMORY
 *         (a work list), or @ref VELO_ERROR_INVALID_ARGUMENT.
 */
velo_error_code_t velo_regex_run(const char *pattern, const char *text,
                                 velo_regex_run_mode_t mode, int64_t from,
                                 int64_t max_program, int64_t max_steps,
                                 int64_t *spans, size_t cap,
                                 int64_t *out_groups);

/**
 * @brief @ref velo_regex_run over the @p text_len bytes at @p text: no NUL
 *        terminator is needed and a NUL byte is an ordinary byte (`.` and the
 *        negated classes match it, `$` fires only at @p text_len). @p text
 *        may be NULL when @p text_len is 0. @ref velo_regex_run is this call
 *        with the text's strlen. The pattern is still a C string.
 */
velo_error_code_t velo_regex_run_n(const char *pattern, const char *text,
                                   size_t text_len, velo_regex_run_mode_t mode,
                                   int64_t from, int64_t max_program,
                                   int64_t max_steps, int64_t *spans,
                                   size_t cap, int64_t *out_groups);

/**
 * @brief @ref velo_regex_run_n that also writes what is left of its budget to
 *        @p left (0 once it is spent; NULL: not wanted). With a negative
 *        @p max_steps, feeding @p left back as `-left` into the next run
 *        charges both against one budget.
 */
velo_error_code_t
velo_regex_run_left_n(const char *pattern, const char *text, size_t text_len,
                      velo_regex_run_mode_t mode, int64_t from,
                      int64_t max_program, int64_t max_steps, int64_t *spans,
                      size_t cap, int64_t *out_groups, int64_t *left);

/**
 * @brief The thread-step budget a run over @p text_len bytes gets under
 *        @p max_steps: @p max_steps (0: @ref VELO_CONFIG_REGEX_MAX_STEPS) plus
 *        @ref VELO_CONFIG_REGEX_STEPS_PER_BYTE per byte, or -@p max_steps
 *        exactly when it is negative. Saturates at INT64_MAX.
 */
int64_t velo_regex_run_budget(int64_t max_steps, size_t text_len);

/**
 * @brief The budget a carried `regex.StepBudget` over @p text_len bytes starts
 *        with: @p max_steps (0: @ref VELO_CONFIG_REGEX_MAX_STEPS) plus
 *        @ref VELO_CONFIG_REGEX_LINE_STEPS_PER_BYTE per byte. Saturates at
 *        INT64_MAX; @p max_steps is not negative.
 */
int64_t velo_regex_run_line_budget(int64_t max_steps, size_t text_len);

/** A match of @ref velo_regex_run in progress: opaque. */
typedef struct velo_regex_run_rec velo_regex_run_t;

/**
 * @brief Starts the match @ref velo_regex_run makes, as a record a caller
 *        runs in quanta (@ref velo_regex_run_step) and reads once it is done
 *        (@ref velo_regex_run_result), so a task can yield its thread
 *        between two quanta. The steps run and what they charge the budget
 *        are the same however the match is cut, so the answer is
 *        @ref velo_regex_run's, a step budget error at the same step
 *        included. A pattern that does not compile, or a @p from outside
 *        the text, gives a record already done.
 * @param pattern  Read here only (the compiled program is held).
 * @param text     Borrowed: it must outlive the record.
 * @param out      The record, which the caller destroys
 *                 (@ref velo_regex_run_destroy); NULL on an error.
 * @return @ref VELO_SUCCESS, @ref VELO_ERROR_INVALID_ARGUMENT or
 *         @ref VELO_ERROR_OUT_OF_MEMORY.
 */
velo_error_code_t velo_regex_run_create(const char *pattern, const char *text,
                                        velo_regex_run_mode_t mode,
                                        int64_t from, int64_t max_program,
                                        int64_t max_steps,
                                        velo_regex_run_t **out);

/**
 * @brief @ref velo_regex_run_create over @p text_len bytes at @p text, as
 *        @ref velo_regex_run_n reads them. The @p text is borrowed, never
 *        copied: it must outlive the record.
 */
velo_error_code_t velo_regex_run_create_n(const char *pattern, const char *text,
                                          size_t text_len,
                                          velo_regex_run_mode_t mode,
                                          int64_t from, int64_t max_program,
                                          int64_t max_steps,
                                          velo_regex_run_t **out);

/**
 * @brief Runs @p run on until its match is done, or until it has spent about
 *        @p quantum thread-steps (it stops between two bytes, once at least
 *        that many are spent), 0 or less for no such stop.
 * @return true when the match is done (NULL too), false when the quantum
 *         stopped it.
 */
bool velo_regex_run_step(velo_regex_run_t *run, int64_t quantum);

/** @brief What is left of @p run's budget, 0 once it is spent. */
int64_t velo_regex_run_budget_left(const velo_regex_run_t *run);

/**
 * @brief The answer of a done @p run, as @ref velo_regex_run gives it:
 *        @p out_groups and @p spans, and the return code.
 * @return @ref velo_regex_run's codes; @ref VELO_ERROR_INVALID_ARGUMENT when
 *         the run is not done.
 */
velo_error_code_t velo_regex_run_result(const velo_regex_run_t *run,
                                        int64_t *spans, size_t cap,
                                        int64_t *out_groups);

/** @brief Frees @p run and gives back the programs it holds (NULL-safe). */
void velo_regex_run_destroy(velo_regex_run_t *run);

/* ========================================================================== */
/* Multi-rule scanner (lexer)                                                 */
/* ========================================================================== */

/**
 * @struct velo_regex_rule_t
 * @brief One lexer rule: a pattern and the token id it produces.
 */
typedef struct {
    int token;           /**< Caller's token id reported on a match.        */
    const char *pattern; /**< Rule pattern (need not be NUL-terminated).    */
    size_t pattern_len;  /**< Length of @c pattern in bytes.                */
} velo_regex_rule_t;

/** Opaque compiled scanner: many rules combined into one automaton. */
typedef struct velo_regex_scanner velo_regex_scanner_t;

/**
 * @struct velo_regex_token_t
 * @brief Result of scanning one token (@ref velo_regex_scan).
 */
typedef struct {
    bool matched;  /**< Whether any rule matched at the offset.              */
    int token;     /**< Token id of the winning rule.                        */
    size_t length; /**< Bytes consumed by the match (0 for a zero-width      */
    /**< match — the caller must guard against non-progress). */
} velo_regex_token_t;

/**
 * @brief Compiles an ordered list of rules into a single scanner automaton.
 *
 * Rule order encodes priority: when two rules match the same (longest) length,
 * the earlier rule wins. Scanner rules do not capture sub-groups (parentheses
 * still group for precedence and alternation).
 *
 * @param rules       Array of @p rule_count rules.
 * @param rule_count  Number of rules (must be >= 1).
 * @param out_scanner Receives the new scanner; release with
 *                    @ref velo_regex_scanner_destroy.
 * @return @ref VELO_SUCCESS or an error code (@ref VELO_ERROR_INVALID_ARGUMENT,
 *         @ref VELO_ERROR_OUT_OF_MEMORY, @ref VELO_ERROR_REGEX_SYNTAX).
 */
velo_error_code_t
velo_regex_scanner_compile(const velo_regex_rule_t *rules, size_t rule_count,
                           velo_regex_scanner_t **out_scanner);

/**
 * @brief Releases a scanner. NULL-safe.
 * @param scanner Scanner from @ref velo_regex_scanner_compile, or @c NULL.
 */
void velo_regex_scanner_destroy(velo_regex_scanner_t *scanner);

/**
 * @brief Matches the next token at @p offset in @p text (anchored, longest).
 *
 * Non-destructive: @p text is not modified, and the caller advances its own
 * cursor by @c out->length. A successful match with @c length == 0 means a rule
 * matched the empty string; the caller must handle that to avoid looping.
 *
 * @note A compiled scanner is never mutated after compile and all match state
 * is per call, so any number of threads may scan one scanner concurrently (the
 * lexer shares one process-wide).
 *
 * @param scanner Compiled scanner.
 * @param text    Subject bytes (not modified).
 * @param len     Total number of bytes in @p text.
 * @param offset  Position at which to match (0 <= offset <= len).
 * @param out     Receives the token result.
 * @return @ref VELO_SUCCESS (inspect @c out->matched), or
 *         @ref VELO_ERROR_INVALID_ARGUMENT /
 *         @ref VELO_ERROR_REGEX_TOO_MANY_THREADS.
 */
velo_error_code_t velo_regex_scan(const velo_regex_scanner_t *scanner,
                                  const char *text, size_t len, size_t offset,
                                  velo_regex_token_t *out);

#endif /* VELO_REGEX_H */
