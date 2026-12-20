/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The decline machinery: the --why-not-native trace,
 * the --decline-report JSON writer, the per-run codegen latches the driver
 * reads back (generator trace, tensor-kernel and TLS use), velo_cg_decline
 * and the whole-program gate program_is_native. */

#include <ctype.h> /* isalnum/tolower (cg_rule_slug) */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_gate_internal.h" /* cg_gen_lazy_fits */
#include "velo/lang/codegen_internal.h"      /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/extern_plan.h" /* the recorded @extern plan */
#include "velo/text_out.h"

/* ---------------------------------------------------------------- declines ---
 */

/* Process-wide, set once by the driver (velo_lang_codegen_trace_declines). Not
 * synchronised: it is a debug switch read on the compile path, which is
 * single-threaded per program. */
static bool g_cg_trace_declines;
/* The DECLARATION currently being gated, so a decline raised deep in the walk
 * can still say WHOSE it is.
 *
 * The trace's whole value is "which declaration, which rule, which line", and
 * it was answering the first question with `?` exactly where it mattered most:
 * a gate deep in a block walk has the failing STATEMENT (which is the useful
 * line) but no declaration, because velo_ast_node_t has no parent pointer and
 * the walkers pass only the subtree. Reported for real —
 * `decline: ?@10: this statement does not lower natively` — where `?` is the
 * program's `main`.
 *
 * Set and RESTORED around the per-declaration gate entry — the discipline
 * g_tsubst's tsubst_bind/tsubst_restore seam (codegen_types.c) formalises; kept
 * hand-rolled here because there is exactly ONE such site, so there is
 * nothing to drift — so a nested gate (a task checked while another is
 * being checked) cannot leave the wrong name behind. A file
 * global rather than a cg_t field because `cg` is `const cg_t *` through the
 * entire gate — threading a mutable one would de-const every gate signature to
 * carry a debug string. Unsynchronised for the same reason g_cg_trace_declines
 * is: the compile path is single-threaded per program. */
static const velo_ast_node_t *g_cg_decline_decl;

void
velo_lang_codegen_trace_declines(bool enabled)
{
    g_cg_trace_declines = enabled;
}

/* --emit-c --trace-gen: emit the generator trace
 * hooks. Process-wide, set once by the driver before compiling, the
 * g_cg_trace_declines posture; codegen_emit copies it into cg_t. */
static bool g_cg_trace_gen;

void
velo_lang_codegen_trace_gen(bool enabled)
{
    g_cg_trace_gen = enabled;
}

bool
cg_trace_gen_requested(void)
{
    return g_cg_trace_gen;
}

/* Process-wide, written once per codegen_emit call, same posture as
 * g_cg_trace_declines just above: the compile path is single-threaded per
 * program, so a plain static needs no synchronisation. Copied out of the
 * per-call cg_t (native_has_tensor_kernel) rather than read from it directly,
 * since cg_t itself does not outlive codegen_emit. */
static bool g_cg_last_used_tensor_kernel;

bool
velo_lang_codegen_used_tensor_kernel(void)
{
    return g_cg_last_used_tensor_kernel;
}

/* codegen_emit's own writer, now in codegen_program.c — a
 * setter rather than an `extern` on the global itself, so this file keeps sole
 * ownership of it (the same encapsulation the getter above already gives
 * every OTHER reader). Declared in codegen_internal.h. */
void
cg_record_used_tensor_kernel(bool used)
{
    g_cg_last_used_tensor_kernel = used;
}

/* The same shape as the tensor bit above. */
static bool g_cg_last_used_tls;

bool
velo_lang_codegen_used_tls(void)
{
    return g_cg_last_used_tls;
}

void
cg_record_used_tls(bool used)
{
    g_cg_last_used_tls = used;
}

/* Contract in codegen_internal.h. The pair exists because the global is static
 * to this file and a gate in codegen_gate*.c has to be able to say "the
 * declines from here down belong to a DIFFERENT declaration". */
const velo_ast_node_t *
cg_decline_scope_push(const velo_ast_node_t *decl)
{
    const velo_ast_node_t *saved = g_cg_decline_decl;
    g_cg_decline_decl = decl;
    return saved;
}

void
cg_decline_scope_pop(const velo_ast_node_t *saved)
{
    g_cg_decline_decl = saved;
}

const velo_ast_node_t *
cg_decline_scope_decl(void)
{
    return g_cg_decline_decl;
}

/* ---------------------------------------------------------- decline report ---
 */
/* The machine-readable twin of the stderr trace above (`--decline-report`):
 * every CG_DECLINE call also writes one JSON object per line
 * (JSON Lines — appendable, and a census over hundreds of programs never has
 * to know a record count up front) to this stream, independent of whether the
 * human-readable trace is on. Same posture as g_cg_trace_declines: a
 * single-threaded-per-program debug seam, no synchronisation.
 *
 * g_cg_decline_report_owned tells `_close` whether it opened the FILE* itself
 * (via `_open`, and so must `fclose` it) or was handed an already-open one
 * (via `_set_stream` — the seam a unit test uses with `tmpfile()`, so a pin
 * never has to manage a path at all, POSIX or Windows).
 * g_cg_decline_report_source is NOT owned either way: it is the caller's
 * `.velo` path (or whatever name they chose), echoed into every record's "file"
 * field so a census tool can regroup per-program declines from a single
 * accumulated stream without threading the filename through separately. */
static FILE *g_cg_decline_report_file;
static bool g_cg_decline_report_owned;
static const char *g_cg_decline_report_source;
/* --facts: each record also names its declaration's module. */
static bool g_cg_decline_report_mods;

void
velo_lang_codegen_decline_report_set_stream(FILE *f, const char *source_path)
{
    /* A caller switching streams (or clearing to NULL) never leaves a
     * previous OWNED file open — `_close` handles that uniformly, so this
     * function is never the one deciding whether to fclose anything. */
    velo_lang_codegen_decline_report_close();
    g_cg_decline_report_file = f;
    g_cg_decline_report_owned = false;
    g_cg_decline_report_source = source_path;
}

bool
velo_lang_codegen_decline_report_open(const char *path, const char *source_path)
{
    FILE *f = fopen(path, "w");
    if (f == NULL) {
        return false;
    }
    velo_lang_codegen_decline_report_set_stream(f, source_path);
    g_cg_decline_report_owned = true;
    return true;
}

void
velo_lang_codegen_decline_report_close(void)
{
    if (g_cg_decline_report_file != NULL) {
        fflush(g_cg_decline_report_file);
        if (g_cg_decline_report_owned) {
            fclose(g_cg_decline_report_file);
        }
    }
    g_cg_decline_report_file = NULL;
    g_cg_decline_report_owned = false;
    g_cg_decline_report_source = NULL;
    g_cg_decline_report_mods = false;
}

void
velo_lang_codegen_decline_report_mods(bool enabled)
{
    g_cg_decline_report_mods = enabled;
}

/* Write @p s (@p len bytes, NOT necessarily NUL-terminated — an AST name's
 * length is a separate field, never re-derived from strlen) to @p f as a
 * JSON string body, quotes included. Escapes the two structural characters
 * (`"`, `\`) and every C0 control byte (JSON forbids an unescaped one
 * literally, RFC 8259 §7); everything else — UTF-8 continuation bytes
 * included — passes through untouched, since every string this ever quotes
 * (a decl name, a reason, a gate file's basename, a caller-supplied source
 * path) is program TEXT copied from the AST or a filesystem path, never
 * attacker-controlled bytes that would need stricter treatment. */
static void
cg_json_write_qstr(FILE *f, const char *s, size_t len)
{
    fputc('"', f);
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '"':
            fputs("\\\"", f);
            break;
        case '\\':
            fputs("\\\\", f);
            break;
        case '\n':
            fputs("\\n", f);
            break;
        case '\r':
            fputs("\\r", f);
            break;
        case '\t':
            fputs("\\t", f);
            break;
        default:
            if (c < 0x20) {
                fprintf(f, "\\u%04x", c);
            } else {
                fputc((int)c, f);
            }
        }
    }
    fputc('"', f);
}

/* Convenience over cg_json_write_qstr for a NUL-terminated C string, or a
 * literal JSON `null` when @p s is NULL — the report's "decl"/"line" fields
 * are genuinely absent, not empty, when a decline names no declaration or
 * carries no source position (mirrors the stderr trace's own `at > 0` /
 * `have_name` branches just below). */
static void
cg_json_write_str_or_null(FILE *f, const char *s)
{
    if (s == NULL) {
        fputs("null", f);
    } else {
        cg_json_write_qstr(f, s, strlen(s));
    }
}

/* Upper bound on a rule ID's SLUG half (the function-name half is whatever
 * `__func__` is — every enclosing function in this backend is well under
 * this on its own). Generous, not tight: a rule ID is read by a human
 * skimming a census table, and the reason text it is built from is a SHORT
 * rule by convention (this file's own decline-tracing doc comment), so 64
 * rarely truncates a real one — see the header comment on the scheme. */
#define CG_RULE_SLUG_MAX 64

/* Upper bound on a whole rule ID: the slug above, plus room for the longest
 * enclosing function name this file's gates realistically have (none is
 * anywhere near 96 — the longest today, `protocol_decl_boundary_copyable_
 * rec`, is 36), plus the ':' joint and the NUL. snprintf truncates safely
 * either way; this only decides where. */
#define CG_RULE_ID_MAX (96 + CG_RULE_SLUG_MAX)

/* Turn @p reason into a lowercase_with_underscores slug: every run of
 * non-alphanumeric bytes becomes ONE `_`, leading/trailing separators are
 * trimmed, and the result is capped at CG_RULE_SLUG_MAX-1 bytes. Multi-byte
 * UTF-8 (none of today's reasons carry any, but a future one might) is not
 * specially handled — a continuation byte is not alnum by this ASCII
 * classification, so it becomes part of a separator run rather than
 * corrupting one, which is a safe (if slightly lossy) default. */
static void
cg_rule_slug(const char *reason, char *out, size_t out_cap)
{
    size_t o = 0;
    bool want_sep = false; /* true once a separator is due, suppressed while
                              nothing alnum has been written yet (trims the
                              leading run) */
    for (const unsigned char *p = (const unsigned char *)reason; *p != '\0';
         p++) {
        if (isalnum(*p)) {
            if (want_sep && o > 0 && o + 1 < out_cap) {
                out[o++] = '_';
            }
            want_sep = false;
            if (o + 1 < out_cap) {
                out[o++] = (char)tolower(*p);
            }
        } else {
            want_sep = true; /* trailing run is simply never flushed */
        }
        if (o + 1 >= out_cap) {
            break;
        }
    }
    out[o] = '\0';
}

/* The STABLE rule ID: `<enclosing C function>:<reason slug>`.
 * Neither half moves when a gate FILE is split or reordered (codegen_gate.c
 * / codegen.c's split is exactly that) — only a renamed function or
 * a reworded reason changes it, and both of those are genuine changes to
 * WHICH rule this is, not incidental churn. `gate_file`/`gate_line` (from
 * `__FILE__`/`__LINE__`) still ride in the JSON record alongside it, for a
 * human who wants to jump to the exact call site of THIS run's binary — they
 * are informational, never part of the ID. */
static void
cg_rule_id(const char *func, const char *reason, char *out, size_t out_cap)
{
    char slug[CG_RULE_SLUG_MAX];
    cg_rule_slug(reason, slug, sizeof slug);
    snprintf(out, out_cap, "%s:%s", func, slug);
}

bool
velo_cg_decline(const velo_ast_node_t *task, const char *reason,
                const char *file, int line, const char *func)
{
    if (g_cg_trace_declines || g_cg_decline_report_file != NULL) {
        /* The task NAME, because "which declaration" is the first question and
         * the error message never answers it. src_name is the name the
         * programmer WROTE for a monomorphized clone (`max[int]`, not
         * `max__int`) — the same choice build_task_info makes, so a trace line
         * and a `ps` row agree. */
        const char *name = "?";
        uint32_t len = 1;
        /* Said outright rather than re-derived from the `?` sentinel below: a
         * node whose text is literally "?" would otherwise be mistaken for
         * nameless. */
        bool have_name = false;
        uint32_t at = 0; /* AST positions are uint32_t; keep the type, do not
                            narrow (tidy's bugprone-narrowing-conversions). */
        /* A NAME ONLY FROM A DECLARATION. Most decline sites pass the failing
         * STATEMENT — that is where the useful line comes from — and a
         * statement node's `text` is not a declaration name at all: a LET's is
         * the bound local, a FOR's is the loop variable, a select CASE's is the
         * capture, a `with ... as d`'s is the alias. Taking it produced
         * confident nonsense like `decline: vv@23` and `decline: y@17`, naming
         * a local as though it were the declaration that failed to lower —
         * a WRONG answer, which this file already records as worse than the
         * `?` it replaced. So the node supplies a name only when it IS a
         * declaration; otherwise the enclosing scope does, below. */
        bool node_is_decl =
            task != NULL &&
            (task->kind == VELO_AST_TASK_DECL ||
             task->kind == VELO_AST_STRUCT_DECL ||
             task->kind == VELO_AST_ENUM_DECL || task->kind == VELO_AST_FIELD ||
             /* JL-S1: a boundary-copyability re-entry names the SUM/PROTOCOL
              * decl node itself (sum_decl_boundary_copyable_rec /
              * protocol_decl_boundary_copyable_rec's CG_DECLINE) — without
              * these two, the name fell back to the ENCLOSING declaration
              * (e.g. `main`) while the LINE still came from the sum/protocol,
              * pairing a name and a line from different declarations (the
              * "confident nonsense" this whole mechanism exists to avoid). */
             task->kind == VELO_AST_SUM_DECL ||
             task->kind == VELO_AST_PROTOCOL_DECL);
        if (node_is_decl) {
            /* A zero LENGTH is as nameless as a NULL pointer — printing it
             * gives `decline: : reason`, which reads as a bug in the tool. */
            if (task->src_name != NULL && task->src_name_len > 0) {
                name = task->src_name;
                len = task->src_name_len;
                have_name = true;
            } else if (task->text != NULL && task->text_len > 0) {
                name = task->text;
                len = task->text_len;
                have_name = true;
            }
        }
        const velo_ast_node_t *named = task;
        if (task != NULL) {
            /* The LINE still comes from whatever node was passed, declaration
             * or not — that is the half a statement node is good for, and the
             * half that turns "somewhere in main" into a place to jump to. */
            at = task->line;
        }
        /* NAME FROM THE ENCLOSING DECLARATION, LINE FROM THE SITE — the two
         * come from different nodes and neither alone is enough. A gate handed
         * a STATEMENT has the line but no name; falling back here means a site
         * does not have to CHOOSE between reporting which declaration and
         * reporting where, which is the trade the block gate was making when it
         * printed `?`. Only fills a name that is still missing, so a site that
         * passes a real declaration is unaffected. */
        if (!have_name && g_cg_decline_decl != NULL) {
            named = g_cg_decline_decl;
            /* src_name THEN text, the same two-step the node's own lookup
             * above makes: src_name carries the name the programmer wrote for a
             * monomorphized clone (`max[int]`), and is NULL for the ordinary
             * non-generic task — which is every task in the case this fallback
             * exists for. Checking only src_name left it printing `?`. */
            if (g_cg_decline_decl->src_name != NULL &&
                g_cg_decline_decl->src_name_len > 0) {
                name = g_cg_decline_decl->src_name;
                len = g_cg_decline_decl->src_name_len;
                /* This IS a real name — the JSON "decl" field below must not
                 * read it as the nameless case just because it arrived via
                 * the fallback rather than the node itself. */
                have_name = true;
            } else if (g_cg_decline_decl->text != NULL &&
                       g_cg_decline_decl->text_len > 0) {
                name = g_cg_decline_decl->text;
                len = g_cg_decline_decl->text_len;
                have_name = true;
            }
        }
        /* Basename, not __FILE__'s absolute path: the path is ~140
         * machine-specific characters and the interesting part is which gate
         * owns the rule. */
        const char *base = strrchr(file, '/');
        base = base != NULL ? base + 1 : file;
        if (g_cg_trace_declines) {
            if (at > 0) {
                velo_text_printf(stderr, "decline: %.*s@%u: %s (%s:%d)\n",
                                 (int)len, name, at, reason, base, line);
            } else {
                velo_text_printf(stderr, "decline: %.*s: %s (%s:%d)\n",
                                 (int)len, name, reason, base, line);
            }
        }
        if (g_cg_decline_report_file != NULL) {
            char rule[CG_RULE_ID_MAX];
            cg_rule_id(func, reason, rule, sizeof rule);
            /* One line, one object — JSON Lines, never a top-level array: a
             * census tool concatenating several programs' reports (or
             * tailing one still being written) never has to find a matching
             * closing `]`. Field order matches the issue's own schema
             * ({file, decl, line, rule, gate_file, gate_line, message}) so a
             * reader diffing this against it sees the same shape. */
            fputs("{\"file\":", g_cg_decline_report_file);
            cg_json_write_str_or_null(g_cg_decline_report_file,
                                      g_cg_decline_report_source);
            fputs(",\"decl\":", g_cg_decline_report_file);
            if (have_name) {
                cg_json_write_qstr(g_cg_decline_report_file, name, len);
            } else {
                fputs("null", g_cg_decline_report_file);
            }
            fputs(",\"line\":", g_cg_decline_report_file);
            if (at > 0) {
                fprintf(g_cg_decline_report_file, "%u", at);
            } else {
                fputs("null", g_cg_decline_report_file);
            }
            fputs(",\"rule\":", g_cg_decline_report_file);
            cg_json_write_str_or_null(g_cg_decline_report_file, rule);
            fputs(",\"gate_file\":", g_cg_decline_report_file);
            cg_json_write_str_or_null(g_cg_decline_report_file, base);
            fprintf(g_cg_decline_report_file, ",\"gate_line\":%d", line);
            fputs(",\"message\":", g_cg_decline_report_file);
            cg_json_write_str_or_null(g_cg_decline_report_file, reason);
            if (g_cg_decline_report_mods) {
                fprintf(g_cg_decline_report_file,
                        ",\"mod\":%u,\"decl_line\":%u",
                        named != NULL ? (unsigned)named->mod_id : 0U,
                        named != NULL ? named->line : 0U);
            }
            fputs("}\n", g_cg_decline_report_file);
        }
    }
    return false;
}

bool
program_is_native(const cg_t *cg)
{
    /* There is NO program-wide async blanket left: every feature that once
     * boxed a whole async program (structs, containers, math, exceptions,
     * files, range, sum, protocol, lambda, value-task) now either threads
     * through a park in the task body or is gated per-use at the task BOUNDARY
     * (spawn arg / await result / select). This comment records why each is
     * safe.
     *
     * STRUCT / SET / DICT / MATH / EXCEPTIONS / FILES / RANGE are NOT in this
     * list: struct/set/dict are arena pointers persisted in the task struct
     * (the arena outlives the task), MATH (float ** / //) is a plain double
     * scalar, EXCEPTIONS ride the fallible latch (already threaded) with
     * try/except/finally lowered by the sync emitter, FILES now have their
     * `velo__files` pool threaded through the async task struct (like the
     * socket pool), and a RANGE value is a by-value `velo_cgrange`
     * {start,stop,step} triple (CT_RANGE) — a scalar-like value field, so it
     * persists in the task struct and threads through a park with no arena or
     * pool. Each can thread through a park and lower in an async task BODY.
     * (Not everything: a `try` whose body itself CONTAINS a park, and a nested
     * try, still box via OTHER gates; a value crossing a task boundary — a
     * spawn arg / non-scalar await result — is declined by native_spawn_ok /
     * the await gate, whether it is by-reference/handle (a File) or a
     * non-allow-listed by-value type (a range: native_spawn_ok admits only
     * scalar/string/chan/List[int]); a by-reference-using SPAWNED CHILD by its
     * per-task gate.)
     *
     * A SUM value (`type X = A | B`) is a by-value {tag, obj} tagged pointer
     * (CT_SUM) whose obj points into the arena — so, like a struct/set/dict, it
     * persists in the task struct and threads through a park by-value with no
     * new machinery; sum_decl is dropped from this blanket. A PROTOCOL value is
     * the same shape — a {tag, obj} velo_cgproto (CT_PROTOCOL) whose obj lives
     * in the arena — so it too threads through a park by-value; protocols is
     * dropped as well. A boundary-copyable sum OR protocol CROSSING a boundary
     * is now deep-copied (see below); a non-copyable one still boxes. The sum +
     * protocol type / tag- dispatch infrastructure is still emitted
     * program-wide via native_has_any (below, keeps program_has_sum_decl) and
     * native_has_protocols.
     *
     * A LAMBDA value is a POINTER to its velo_cgclosure_<m> record (CT_FUNC;
     * one record type per signature): the record and its captures live in the
     * per-task arena
     * (which outlives the task), so — like a struct — the pointer persists
     * in the task struct and threads through a park by-value with no new
     * machinery; nlambdas is dropped from this blanket.
     * A closure CROSSING a boundary still boxes: its env is in the CURRENT
     * task's arena, which the joined child's frees would dangle
     * (native_spawn_ok's arg allow-list excludes CT_FUNC; select admits only
     * scalar/enum/str, and await admits those plus deep-copyable
     * struct/container — never CT_FUNC). The closure infrastructure (the
     * velo_cgclosure_<m> typedefs + the per-lambda make/dispatch helpers) is
     * still emitted program-wide via native_has_closures (below, kept).
     *
     * A VALUE-TASK (a bare task name / module-function `m.f` used as a value)
     * is a pointer to the SAME record shape, a STATIC one
     * (velo_cgthunk_<t>_rec, owner/layout NULL, its fn a velo_cgthunk_
     * wrapper calling the underlying velo_user_ task) — no captured state at
     * all, so it is if anything simpler than a lambda: nothing to keep
     * alive. It threads through a park by-value like a lambda; nvalue_tasks is
     * dropped from this blanket too. A value-task CROSSING a boundary boxes for
     * the same reason a lambda does (CT_FUNC is absent from every boundary
     * allow-list). native_has_closures (below) still emits the thunk +
     * dispatch infrastructure program-wide.
     *
     * A List crossing a boundary is deep-copied.
     *
     * A SUM (CT_SUM) or PROTOCOL (CT_PROTOCOL) value crossing a task boundary
     * is now deep-copied too: the {tag, obj} velo_cgproto is deep-copied into
     * the destination arena via velo_cgproto_copy (tag-dispatch to the obj
     * struct's velo_cguser_<S>___I___copy) at EVERY task boundary — a spawn ARG
     * (native_spawn_ok, privatised at the child), an await RESULT and a select
     * CAPTURE (domain_await_ok / native_select_ok, deep-copied at the child's
     * fulfill into a region the child owns and the owner adopts). Each admits
     * only a
     * boundary-copyable cgproto: a sum whose every variant is copyable, or a
     * protocol whose every satisfying struct is copyable (the OPEN implementor
     * set). So the last async blanket term (a sum-typed param,
     * async_has_any_param) is GONE, replaced by these per-use gates, exactly as
     * protocol/lambda rely on theirs. There is no program-wide async blanket
     * left.
     */
    if (!cg_gen_lazy_fits(cg)) {
        const velo_ast_node_t *at = find_main_task(cg);
        return CG_DECLINE(at != NULL ? at : cg->prog,
                          "more lazily-pulled generators in the program than "
                          "the step machinery holds (VELO_GEN_MAX_LAZY)");
    }
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (decl_is_extern(d)) {
            /* A MULTI-VALUE derived return lowers as the per-shape CT_TUPLE
             * (built BY VALUE) or, for a homogeneous shape (`Tuple[int,
             * int]` -- an `-> i32` with an `Out[i32]`), as the slot list
             * the backend gives every uniform tuple, minted in the arena the
             * wrapper then takes (extern_out_lowers_as_list). */
            /* A by-value-struct C RETURN alongside an out: the wrapper's
             * return-type chain tests the struct BEFORE has_outs, so it would
             * emit `struct X *` while the call site assigns the derived tuple
             * -- uncompilable C out of an --emit-c that exits 0, and the out
             * temp written then dropped. The VM runs it correctly, so this is
             * a decline, not a shared gap. (A `str` return rides tuple
             * position 0 as a fresh arena copy.) */
            const velo_lang_extern_decl_plan_t *odp = cg_extplan(cg, d);
            const bool has_outs = odp != NULL && odp->nouts > 0;
            if (has_outs &&
                extern_returns_native_struct(cg, d->mod_id, d) != NULL) {
                return CG_DECLINE(d,
                                  "an '@extern' out-parameter result whose C "
                                  "return is a by-value struct does not "
                                  "lower natively");
            }
            /* A UNIFORM-out derived return (`-> i32` with an `Out[i32]`: a
             * list-shaped tuple) is NOT declined here: its
             * wrapper returns the derived type's slot list
             * (extern_out_lowers_as_list), and the residue that cannot -- no
             * recorded type, or an element no slot stores -- is declined per
             * CALL SITE (native_expr_ok's extern arm), so a declaration nobody
             * calls never costs the whole program its native lowering. */
            continue; /* an @extern decl emits no C of its own — the header
                         provides the type / prototype; it is native by way of
                         being skipped everywhere (calls emit the C symbol) */
        }
        if (d->kind == VELO_AST_ENUM_DECL) {
            /* The enum TYPE itself lowers to a C enum unconditionally —
             * nothing gates that half. Its METHODS are ordinary
             * native free functions and DO need gating, exactly as a
             * struct's do (enum_is_native mirrors struct_is_native's method
             * loop) — a declining method must decline the whole program here,
             * not crash the emitter downstream. */
            if (!enum_is_native(cg, d)) {
                return CG_DECLINE(d, "enum method does not lower natively");
            }
            continue;
        }
        if (d->kind == VELO_AST_PROTOCOL_DECL) {
            continue; /* a protocol is a compile-time contract; the native path
                         emits a tag-dispatch helper, not a runtime decl */
        }
        if (d->kind == VELO_AST_REFINE_DECL) {
            continue; /* a refinement (`type X = B where …`) is ERASED: it
                         keeps its base's representation and its base's type
                         kind, so it lowers to nothing and no emitter ever
                         sees one. Skipped BY NAME because this loop closes
                         with a catch-all decline — the same reason IMPORT
                         and CONST_DECL are named below. */
        }
        if (d->kind == VELO_AST_SUM_DECL) {
            continue; /* a sum is a compile-time type; a sum value is one of its
                         variant structs, carried as an `any`-style {tag, obj}
                         tagged pointer — no runtime decl of its own */
        }
        if (d->kind == VELO_AST_IMPORT) {
            continue; /* the module boundary the loader carries into the merged
                         program so the front end can scope names to it. It
                         declares nothing and lowers to nothing; the loop's
                         closing `return false` is a whitelist, so it must be
                         skipped BY NAME or an importing program is refused
                         wholesale. */
        }
        if (d->kind == VELO_AST_CONST_DECL) {
            continue; /* a compile-time value: every reference to it was folded
                         into its literal by the checker, so it lowers to
                         nothing and reaches no emitter. Skipped BY NAME for the
                         same reason as IMPORT above — the whitelist would
                         otherwise refuse any program declaring one. */
        }
        if (d->kind == VELO_AST_STRUCT_DECL) {
            if (!struct_is_native(cg, d)) {
                return CG_DECLINE(d, "struct does not lower natively");
            }
            /* The keyed helpers and the shared derived dunders name the
             * struct in a fixed buffer (user_name_fits). */
            if (!user_name_fits(cg, d) && (program_uses_struct_set_of(cg, d) ||
                                           program_uses_struct_dict_of(cg, d) ||
                                           struct_has_shared_derived(cg, d))) {
                return CG_DECLINE(d, "a keyed or @derive'd struct's C name is "
                                     "past the buffered name cap "
                                     "(CG_CNAME_BUF_MAX)");
            }
            continue;
        }
        if (d->kind != VELO_AST_TASK_DECL) {
            return CG_DECLINE(d, "declaration kind not lowered natively");
        }
        if (!task_is_native(cg, d)) {
            /* The task's OWN gate has already traced the specific rule; this
             * line is the enclosing scope reporting the same refusal as it
             * unwinds, which is why a trace reads bottom-up. */
            return CG_DECLINE(d, "task does not lower (see the lines above)");
        }
        /* main is checked like any task (its body/signature must lower); its
         * RETURN TYPE is owned by the checker (main_return_cannot_escape), and
         * whether a `main` EXISTS is the caller's concern (emit_program), not
         * this gate's — program_is_native answers only "does all the code
         * lower?". */
        /* `main(args: List[str])` is not a PROGRAM-mode
         * shape only; MODULE mode must not decline it unconditionally: the
         * factory's argument line was the shell's own line, verbatim, via
         * the velo__args member, with no equivalent recording to build a
         * list FROM. The gap is closed by a TOKENIZER
         * (velo_cg_tokenize_list, cgobj.h) that the sync entry's prologue below
         * calls over that same member, so a sync module main may declare
         * either shape, and the async prologue reads the same member. */
        if (is_entry_task(cg, d) && task_ret_ctype(cg, d) == CT_ERRUNION) {
            /* An ASYNC main (a Domain owner, or one syntactically async)
             * emits through emit_native_async_run, which
             * carries the same velo__err_msg member and terminate-time
             * render (emit_main_error_render) emit_native_main_task does —
             * so it faces exactly the rules below, no more. */
            /* A FALLIBLE main has no caller to gate its OK half
             * at an await/spawn boundary the way an ordinary fallible task
             * does (native_await_ok / the sync-call-to-async gate above) —
             * the HOST DRIVER is main's only "caller", and it can only build
             * the per-shape velo_cgeu_* type for an ok half eu_cname_buf can
             * name (int/float/bool/str/struct). The checker also admits an
             * enum or None ok half here (main_return_cannot_escape holds a
             * fallible main's OK half to the SAME rule as an unfallible
             * one) — those programs are real (the VM runs them), so this is
             * a DECLINE, not a crash: emit_native_main_task would otherwise
             * reach the same eu_cname_buf failure with no gate to have
             * caught it first. */
            const struct velo_lang_type *rt = task_ret_type(d);
            char eun[CG_CNAME_BUF_MAX];
            if (!eu_cname_buf_in_task(cg, rt, eun, sizeof eun)) {
                return CG_DECLINE(d, "main's fallible ok half does not lower "
                                     "natively (int/float/bool only)");
            }
            const struct velo_lang_type *ert = tsubst_resolve(rt);
            if (ert == NULL || ert->sdecl == NULL ||
                (ert->sdecl->kind != VELO_AST_STRUCT_DECL &&
                 ert->sdecl->kind != VELO_AST_SUM_DECL)) {
                return CG_DECLINE(d, "main's fallible error half is neither "
                                     "an error struct nor a union of them");
            }
            /* The driver's error-half render (emit_main_error_render) CALLS
             * the error struct's `__str__` (each variant's, for a union) as
             * a plain C function at terminate; a `__str__` that PARKS has
             * only a state-machine run_fn, so the call would name a symbol
             * nothing defines (uncompilable C, `--emit-c` exiting 0; true of
             * a SYNC fallible main too). */
            size_t nerr = ert->sdecl->kind == VELO_AST_SUM_DECL
                              ? ert->sdecl->items.count
                              : 1;
            for (size_t i = 0; i < nerr; i++) {
                const velo_ast_node_t *vd = ert->sdecl;
                if (vd->kind == VELO_AST_SUM_DECL) {
                    const velo_ast_node_t *v = vd->items.items[i];
                    vd = find_struct_by_name(cg, v->mod_id, v->text,
                                             v->text_len);
                    if (vd == NULL) {
                        return CG_DECLINE(d, "main's fallible error variant "
                                             "does not resolve to a struct");
                    }
                }
                if (struct_parking_str(cg, vd) != NULL) {
                    return CG_DECLINE(d, "main's fallible error struct has a "
                                         "`__str__` that parks; the driver's "
                                         "error render cannot call it");
                }
            }
        }
    }
    return true; /* every declaration lowers to native C */
}
