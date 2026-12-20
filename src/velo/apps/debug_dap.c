/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

#include "velo/apps/debug_dap.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <errno.h>
#include <poll.h>
#include <unistd.h>
#endif

#include "velo/apps/linked_modules.h"
#include "velo/apps/module_command.h"
#include "velo/lang/ast.h"       /* velo_ast_node_t */
#include "velo/lang/debuglang.h" /* the REPL request latch continue/step set */
#include "velo/lang/print_stream.h" /* velo_lang_set_print_stream */
#include "velo/lang/value.h" /* velo_lang_cell_t, velo_lang_cell_none, kinds */
#include "velo/lang/vm.h"    /* velo_lang_run_vm */
#include "velo/lang/vmdebug.h"
#include "velo/text_out.h"
#include "velo/types.h" /* velo_error_code_t, VELO_SUCCESS */
#include "velo/utils/log.h"

/** @brief How long the poll hook waits for a during-run frame before yielding
 *  the controller (ms). The debuggee, its children and its timers share this
 *  one single-core engine, so a blocking read here would freeze them while the
 *  IDE is idle — the same trade, and the same 20-50 ms answer, debug_repl.c and
 *  the shell REPL make (DEC-D2-PROMPT (a), re-answered in §6.3). */
#define VELO_APPS_DAP_POLL_TIMEOUT_MS 20

/** @brief The largest DAP header line the driver will read. A DAP header block
 *  is a `Content-Length:` line and a blank line; 256 bytes is far past any real
 *  one, and a longer line is a malformed stream. */
#define VELO_APPS_DAP_HEADER_MAX 256

/** @brief An upper bound on one frame's body, so a malformed or hostile
 *  `Content-Length` cannot ask the driver to allocate unboundedly. DAP messages
 *  are small and human-paced; 16 MiB is generous headroom for a pathological
 *  `setBreakpoints` and still a hard ceiling. */
#define VELO_APPS_DAP_FRAME_MAX (16UL * 1024UL * 1024UL)

/* EVERYTHING BELOW, up to the entry point, is the POSIX driver and compiles
 * only off Windows (DEC-D3-WINDOWS). The transport is `open_memstream` + a
 * stdin `poll()`/`read(2)`, none of which MinGW's msvcrt provides — an
 * unguarded object would fail the `win_build` MinGW link with an undefined
 * `open_memstream` (the whole reason this guard exists). On Windows only the
 * stub arm of velo_apps_debug_dap_run below is compiled, so the object carries
 * zero POSIX symbols. The debuggee side (`velo --debug`) already works on
 * Windows; only this server transport is fenced. */
#if !defined(_WIN32)

/*
 * THE DRIVER'S STATE — everything the DAP session remembers that the velo
 * handler cannot, because the handler is a fresh stateless task per message
 * (the same split debug_repl.c documents against the `dbg` module). A
 * file-static because the session is one per process.
 */
static struct {
    int in_fd;    /**< stdin's descriptor; read raw (unbuffered) so poll() and
                     the exact-N body read never race stdio's buffer. */
    FILE *out;    /**< stdout; the protocol stream, framed. */
    int64_t seq;  /**< The NEXT server seq. Handed to the handler as the base it
                     numbers a dispatch's messages from; advanced here by however
                     many messages the handler emitted. */
    bool saw_run; /**< The handler asked to start the debuggee
                     (`configurationDone` → `#dap run`). */
    bool saw_disconnect; /**< The client disconnected (a `disconnect` request →
                            `#dap disconnect`, or stdin EOF). */
    bool killed;         /**< The mid-run kill for a disconnect was issued. */
    bool announced; /**< The CURRENT stop (if any) has already been dispatched
                        to the handler as a `stop` envelope. `debug_repl.c`'s
                        own `announced` latch, same reason: cleared once the
                        session reports no stop, which is what makes the next
                        one dispatch. */
    FILE *run_cap;  /**< The debuggee's own `print` capture (installed as
                        this thread's print stream for the whole run,
                        D3-S5) — drained to `output` events by
                        dap_drain_output. NULL only in the fatal,
                        session-aborting case open_memstream failed at
                        startup. */
    char *run_cap_buf;  /**< open_memstream's buffer for run_cap. */
    size_t run_cap_len; /**< ...and its current size (grows monotonically for
                            the life of the stream). */
    size_t out_drained; /**< How much of run_cap_buf has already been
                            forwarded as `output` events. Read FORWARD from
                            here, never rewound: unlike debug_shell.c's
                            transcript (which closes and reopens its capture
                            per drain, since a REPL reply wants a fresh
                            transcript next time), this stream stays open for
                            the whole run, so there is nothing to reopen and
                            no reopen-failure hazard to guard against — the
                            buffer simply keeps growing for as long as the
                            debuggee keeps printing (the retained bytes are
                            its TOTAL LIFETIME stdout, not one DAP message),
                            which a real program's output is small enough
                            to make a non-issue; see
                            VELO_APPS_DAP_OUTPUT_CHUNK_MAX's own doc for the
                            cost that DOES bite (the handler's escaper, over
                            one drained slice) and how draining bounds it. */
} g_dap;

/* ------------------------------------------------------------------ framing */

/* Read one line (up to the next '\n') from @p fd into @p buf, NUL-terminated
 * and stripped of a trailing '\r'. Returns the line length, or -1 at EOF before
 * any byte was read. Reads a byte at a time with read(2): DAP header lines are
 * tiny and human-paced, and byte reads keep the stream free of stdio buffering
 * so the poll hook's poll() sees the true readiness of the fd. */
static int
dap_read_line(int fd, char *buf, size_t cap)
{
    size_t i = 0;
    for (;;) {
        char c;
        ssize_t r = read(fd, &c, 1);
        if (r < 0 && errno == EINTR) {
            continue; /* a signal interrupted the read; it is not EOF */
        }
        if (r <= 0) {
            if (i == 0) {
                return -1; /* EOF (or error) with nothing read */
            }
            break; /* EOF after a partial line: treat what we have as the line
                    */
        }
        if (c == '\n') {
            break;
        }
        if (i + 1 < cap) {
            buf[i++] = c;
        }
        /* A line longer than the buffer is silently truncated to it — a
         * Content-Length line never approaches the cap, and a truncated header
         * fails the numeric parse below, which is the loud outcome. */
    }
    if (i > 0 && buf[i - 1] == '\r') {
        i--;
    }
    buf[i] = '\0';
    return (int)i;
}

/* Read exactly @p n bytes from @p fd into @p buf. Returns true only when all
 * @p n arrived — the whole point of DAP framing is that a body is read in full
 * before it is parsed, so a short read is looped, and a real EOF mid-body is a
 * truncated frame (false), never a partial one handed on as if complete. */
static bool
dap_read_exact(int fd, char *buf, size_t n)
{
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, buf + got, n - got);
        if (r < 0 && errno == EINTR) {
            continue; /* a signal interrupted the read; not a truncated frame */
        }
        if (r <= 0) {
            return false; /* EOF or error before the body was complete */
        }
        got += (size_t)r;
    }
    return true;
}

/* Read one DAP frame: the header block, then exactly Content-Length body bytes.
 * Returns a malloc'd, NUL-terminated body (its length in @p out_len; the body
 * may itself contain NULs in principle, though DAP JSON never does), or NULL at
 * EOF / on a malformed or oversized frame. The caller frees it. */
static char *
dap_read_frame(int fd, size_t *out_len)
{
    char line[VELO_APPS_DAP_HEADER_MAX];
    long content_length = -1;
    for (;;) {
        int n = dap_read_line(fd, line, sizeof line);
        if (n < 0) {
            return NULL; /* EOF between frames — the client is gone */
        }
        if (n == 0) {
            break; /* the blank line ends the header block */
        }
        /* "Content-Length:" is 15 bytes. Other headers (there are none in DAP
         * over stdio today) are ignored, as the spec allows. */
        if (strncmp(line, "Content-Length:", 15) == 0) {
            content_length = strtol(line + 15, NULL, 10);
        }
    }
    if (content_length < 0 ||
        (unsigned long)content_length > VELO_APPS_DAP_FRAME_MAX) {
        return NULL; /* no length, or an implausible one */
    }
    char *body = malloc((size_t)content_length + 1);
    if (body == NULL) {
        return NULL;
    }
    if (!dap_read_exact(fd, body, (size_t)content_length)) {
        free(body);
        return NULL;
    }
    body[content_length] = '\0';
    if (out_len != NULL) {
        *out_len = (size_t)content_length;
    }
    return body;
}

/* Frame and write one already-built protocol message (a JSON line the handler
 * produced, or the C-built error response). Flushed immediately: an IDE waits
 * on the response before it does anything, so a message that lingers in a
 * buffer is a hang. */
static void
dap_write_frame(const char *body, size_t len)
{
    fprintf(g_dap.out, "Content-Length: %zu\r\n\r\n", len);
    fwrite(body, 1, len, g_dap.out);
    fflush(g_dap.out);
}

/* True when a frame can begin to be read without blocking. POLLHUP counts as
 * ready so the read below observes EOF and the session ends, rather than
 * spinning on a closed pipe. */
static bool
dap_input_ready(int fd)
{
    struct pollfd pfd = {.fd = fd, .events = POLLIN, .revents = 0};
    int ready = poll(&pfd, 1, VELO_APPS_DAP_POLL_TIMEOUT_MS);
    /* POLLERR/POLLNVAL are reported unconditionally by poll(); count them as
     * "ready" so the follow-up read observes the error/EOF promptly rather than
     * only when the debuggee ends on its own. */
    return ready > 0 &&
           (pfd.revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) != 0;
}

/* --------------------------------------------------------------- dispatch */

/* The ONE C-built protocol shape (DEC-D3-EVENTS): a fixed error response for a
 * handler that faulted or produced a line that is not a message. Every string
 * is a driver-owned constant, so there is no user data to escape — the reason
 * the design lets the driver author exactly this one shape and nothing else.
 * request_seq is 0 because a faulted dispatch cannot be trusted to have carried
 * the request's own seq back. */
static void
dap_emit_c_error(void)
{
    char body[192];
    int n = snprintf(body, sizeof body,
                     "{\"seq\":%lld,\"type\":\"response\",\"request_seq\":0,"
                     "\"success\":false,\"command\":\"\",\"message\":"
                     "\"internal DAP handler error\"}",
                     (long long)g_dap.seq);
    if (n < 0 || (size_t)n >= sizeof body) {
        return; /* unreachable: the format is fixed and small */
    }
    g_dap.seq += 1;
    dap_write_frame(body, (size_t)n);
}

/* Interpret the handler's reply: the capture holds one line per emitted item.
 * A line starting with '{' is a DAP message (framed and forwarded, and counted
 * so the seq counter advances); a line starting with "#dap " is a control
 * directive for the driver (consumed, never forwarded); anything else is a
 * handler bug answered with the C-built error response. The '{' / '#' split is
 * unambiguous — the json writer never emits a message line that does not open
 * with '{'. Advances the seq counter by the number of MESSAGE lines forwarded,
 * and returns the number of NON-EMPTY lines seen of any kind (message,
 * directive or bad) — so a caller can tell "the handler said nothing at all"
 * (0, a fault before any print) from "the handler already had its bad line
 * answered" (>0), and not emit a SECOND error for the same fault. */
static long
dap_process_reply(const char *buf, size_t len)
{
    long messages = 0;
    long lines = 0;
    size_t start = 0;
    for (size_t i = 0; i <= len; i++) {
        if (i != len && buf[i] != '\n') {
            continue;
        }
        size_t line_len = i - start;
        const char *line = buf + start;
        if (line_len > 0) {
            lines++;
            if (line[0] == '{') {
                dap_write_frame(line, line_len);
                messages++;
            } else if (line_len >= 5 && strncmp(line, "#dap ", 5) == 0) {
                const char *d = line + 5;
                size_t dlen = line_len - 5;
                if (dlen >= 3 && strncmp(d, "run", 3) == 0) {
                    g_dap.saw_run = true;
                } else if (dlen >= 10 && strncmp(d, "disconnect", 10) == 0) {
                    g_dap.saw_disconnect = true;
                }
                /* An unknown directive is ignored: the handler and driver are
                 * versioned together, so this cannot be a real client's doing.
                 */
            } else {
                dap_emit_c_error();
            }
        }
        start = i + 1;
    }
    g_dap.seq += messages;
    return lines;
}

/* Register the `dap` module on first use (velo_apps_linked_module_register;
 * the DAP driver is single-threaded, which serialises it), then drive the
 * handler over @p envelope with a fresh capture stream, and forward whatever it
 * printed. Returns the count of non-empty reply lines (see dap_process_reply);
 * a return of 0 means the handler produced nothing. */
static long
dap_dispatch_envelope(const char *envelope)
{
    (void)velo_apps_linked_module_register("dap");
    char *cap_buf = NULL;
    size_t cap_len = 0;
    FILE *cap = open_memstream(&cap_buf, &cap_len);
    if (cap == NULL) {
        dap_emit_c_error();
        return 1; /* the error IS the reply — do not let a caller add a second
                   */
    }
    /* velo_apps_module_command_run installs `cap` as this thread's print stream
     * around the drive and restores the previous one after, so the handler's
     * `print` lands in the capture and the run-capture stream (below) is
     * restored underneath it. */
    (void)velo_apps_module_command_run("dap", "main", cap, envelope);
    fclose(cap); /* flushes and NUL-terminates cap_buf */
    long lines = dap_process_reply(cap_buf, cap_len);
    free(cap_buf);
    return lines;
}

/* Drain the SAME REPL-request latch debug_repl.c's own driver consumes
 * (debuglang.h): every ACCEPTED `continue`/`next`/`stepIn`/`stepOut` sets it
 * from inside the `debug` module core, regardless of which velo module made
 * the call — dap.velo calls the identical rows dbg.velo does. Reset the
 * `announced` stop latch IMMEDIATELY here, in the SAME poll call that
 * dispatched the resume, rather than waiting for a LATER poll to observe
 * `velo_lang_debug_stopped() == false` first: that observation is a RACE — a
 * step that resumes and re-stops entirely BETWEEN two poll() calls never
 * shows the intermediate false, so `announced` would stay true and the new
 * stop would be silently swallowed (measured: a `next` request would hang
 * forever with no `stopped` event, exactly the shape debug_repl.c's own
 * `repl_apply_request` exists to prevent for its own prompt). */
static void
dap_take_repl_request(void)
{
    if (velo_debuglang_repl_take() == VELO_DEBUGLANG_REPL_CONTINUE) {
        g_dap.announced = false;
    }
}

/* Dispatch one client request. The envelope is `<baseSeq> request\n<body>`. A
 * request that yields NO reply line at all is a handler that faulted before it
 * printed anything — answered with ONE C-built error so the client is never
 * left waiting for a response. A fault that DID print a partial line was
 * already answered inside dap_process_reply, so this fallback fires only on
 * true silence, never a second time (the review's double-error finding). */
static void
dap_dispatch_request(const char *body)
{
    char header[64];
    int hn =
        snprintf(header, sizeof header, "%lld request\n", (long long)g_dap.seq);
    if (hn < 0 || (size_t)hn >= sizeof header) {
        dap_emit_c_error();
        return;
    }
    size_t blen = strlen(body);
    char *env = malloc((size_t)hn + blen + 1);
    if (env == NULL) {
        dap_emit_c_error();
        return;
    }
    memcpy(env, header, (size_t)hn);
    memcpy(env + hn, body, blen + 1);
    long lines = dap_dispatch_envelope(env);
    free(env);
    if (lines == 0) {
        dap_emit_c_error();
    }
    dap_take_repl_request();
}

/* Dispatch the run-end event pair. The envelope is `<baseSeq> run-end <code>`;
 * the handler answers with `terminated` then `exited`. */
static void
dap_dispatch_run_end(int code)
{
    char env[64];
    int n = snprintf(env, sizeof env, "%lld run-end %d", (long long)g_dap.seq,
                     code);
    if (n < 0 || (size_t)n >= sizeof env) {
        return;
    }
    (void)dap_dispatch_envelope(env);
}

/* Dispatch a NEW STOP the poll hook just detected (a breakpoint, a step
 * landing, or an armed pause taking effect). The envelope is `<baseSeq> stop`
 * with no payload: the handler reads the stop's own details straight off the
 * `debug` rows (`stop_reason`/`stop_task_id` — the same rows dbg.velo's
 * `where` uses), so nothing needs marshalling across this boundary. The
 * handler answers with the `stopped` event. */
static void
dap_dispatch_stop(void)
{
    char env[32];
    int n = snprintf(env, sizeof env, "%lld stop", (long long)g_dap.seq);
    if (n < 0 || (size_t)n >= sizeof env) {
        return;
    }
    (void)dap_dispatch_envelope(env);
}

/** @brief The most bytes one `output` envelope carries. Not a protocol limit —
 *  it bounds the velo handler's own cost: `json.velo`'s `_escape_str` builds
 *  its result with `out = out + c` (O(n) per append), so ONE envelope over an
 *  undrained megabyte is O(n^2) in the handler, not in this driver. MEASURED
 *  (review, D3-S5): a straight-line 4000-print loop with no yield point (so
 *  the whole run drains as a single envelope) took 13.4s through the
 *  unchunked drain and 0.35s chunked at this size — a program that would
 *  otherwise appear to hang rather than merely print slowly. Small enough
 *  that even a pathological print storm costs a bounded amount per envelope,
 *  large enough that ordinary output (a print per iteration of a real loop)
 *  still drains in one envelope per tick, same as before. */
#define VELO_APPS_DAP_OUTPUT_CHUNK_MAX 4096

/* Forward any NEW debuggee `print` output as one or more `output` envelopes
 * (D3-S5), each at most VELO_APPS_DAP_OUTPUT_CHUNK_MAX bytes (see its own
 * doc). Called every poll tick, BEFORE the new-stop check (see dap_poll) — a
 * print right before a breakpoint lands must reach the client as an `output`
 * event ahead of the `stopped` event it precedes, and this is the one place
 * both are ordered against each other. Called once more after
 * velo_lang_run_vm returns, to flush whatever the very last tick could not
 * have seen yet. A no-op when there is nothing new (the common case, most
 * ticks). */
static void
dap_drain_output(void)
{
    if (g_dap.run_cap == NULL) {
        return;
    }
    fflush(g_dap.run_cap);
    while (g_dap.out_drained < g_dap.run_cap_len) {
        const unsigned char *base =
            (const unsigned char *)g_dap.run_cap_buf + g_dap.out_drained;
        size_t avail = g_dap.run_cap_len - g_dap.out_drained;
        size_t chunk = avail;
        if (chunk > VELO_APPS_DAP_OUTPUT_CHUNK_MAX) {
            chunk = VELO_APPS_DAP_OUTPUT_CHUNK_MAX;
            /* Back the cut off a UTF-8 CONTINUATION byte (10xxxxxx,
             * 0x80-0xBF): `base[chunk]` is the first byte of what would
             * become the NEXT chunk, and if it continues a sequence this cut
             * falls strictly inside it — one already-drained chunk plus the
             * next would each carry a truncated sequence, and `_escape_str`
             * (json.velo) passes 0x80-0xFF through UNCHANGED, so escaping
             * either half yields a JSON string that is not valid UTF-8.
             * Backing up at most 3 bytes always reaches a safe cut: the
             * longest UTF-8 sequence is 4 bytes and its LEAD byte
             * (0xC0-0xF7) is never itself a continuation byte, so the loop
             * cannot run past the sequence's own start. When `avail` is the
             * true end of everything written so far (the `chunk == avail`
             * arm above), no backoff is needed — a `print` call's underlying
             * write is never interrupted mid-sequence in this
             * single-threaded, cooperative driver. */
            unsigned back = 0;
            while (chunk > 0 && back < 3 && (base[chunk] & 0xC0) == 0x80) {
                chunk--;
                back++;
            }
        }
        char header[64];
        int hn = snprintf(header, sizeof header, "%lld output\n",
                          (long long)g_dap.seq);
        /* Mark it consumed regardless of what follows: dropping a slice of
         * output on an allocation failure beats retrying it forever on every
         * later tick (and every later tick besides). */
        g_dap.out_drained += chunk;
        if (hn < 0 || (size_t)hn >= sizeof header) {
            continue;
        }
        char *env = malloc((size_t)hn + chunk + 1);
        if (env == NULL) {
            continue;
        }
        memcpy(env, header, (size_t)hn);
        memcpy(env + hn, base, chunk);
        env[hn + chunk] = '\0';
        (void)dap_dispatch_envelope(env);
        free(env);
    }
}

/* ----------------------------------------------------------- the two hooks */

/*
 * THE PRE-RUN CONFIG PHASE, and — exactly as debug_repl.c argues — it has to be
 * the ARM hook, not the first poll. `arm` runs once, before ANY task is queued,
 * so a BLOCKING frame read here cannot freeze an engine (there is none yet) and
 * a breakpoint a later slice sets lands before the debuggee's first
 * instruction. The phase reads frames until the handler says `#dap run`
 * (configurationDone) — or the client disconnects / stdin ends first.
 */
static void
dap_arm(const velo_lang_program_t *program, void *ctx)
{
    (void)program;
    (void)ctx;
    while (!g_dap.saw_run && !g_dap.saw_disconnect) {
        size_t body_len = 0;
        char *body = dap_read_frame(g_dap.in_fd, &body_len);
        if (body == NULL) {
            /* EOF before configuration completed: the client is gone. Treat it
             * as a disconnect so the poll hook kills the (about-to-run)
             * debuggee rather than running it to completion for nobody. */
            g_dap.saw_disconnect = true;
            return;
        }
        dap_dispatch_request(body);
        free(body);
    }
}

static bool
dap_poll(void *ctx)
{
    (void)ctx;

    if (g_dap.saw_disconnect) {
        /* The client left (a `disconnect` request, or EOF). Kill the debuggee
         * once — a future park is already in velo_task_apply_signal's cancel
         * set, so a stopped or running task unwinds and clears its own stop —
         * then wait for it to go before retiring the controller. No run-end
         * events, and — the same reason — NO `output` EVENTS EITHER (review,
         * D3-S5): the client is not listening, it already has its
         * `disconnect` response, and framing a message onto a stdout it may
         * have closed is a write this driver did not make before D3-S5 added
         * the drain. Checked FIRST, before dap_drain_output below, so a
         * disconnect this tick returns without ever calling it. */
        if (!g_dap.killed) {
            g_dap.killed = true;
            (void)velo_lang_debug_kill_debuggee();
        }
        if (velo_lang_debug_debuggee_alive()) {
            return true;
        }
        velo_lang_debug_detach();
        return false;
    }

    /* Drain any print output produced since the last tick BEFORE anything
     * else this tick does — see dap_drain_output's own doc for why the order
     * matters (a print right before a new stop must reach the client as an
     * `output` event ahead of that stop's `stopped` event). */
    dap_drain_output();

    if (!velo_lang_debug_debuggee_alive()) {
        /* The program finished. Retire the controller; the driver's run
         * function emits terminated/exited once velo_lang_run_vm returns, where
         * the real exit status is known (a poll-hook emit would only ever see
         * "it ended"). The detach cannot latch abandonment here for the reason
         * debug_repl.c spells out: a finished VM task cleared its own stop on
         * the way out, so velo_lang_debug_stopped() is already false. */
        velo_lang_debug_detach();
        return false;
    }

    /* A NEW STOP (a breakpoint, a step landing, or a pause taking effect):
     * announce it once, exactly as debug_repl.c's own `announced` latch does,
     * so a client sees one `stopped` event per stop rather than one per poll
     * tick while the client happens to be otherwise idle. Cleared the moment
     * the session reports no stop, which is what lets the SAME site announce
     * again after a `continue`/step resumes through it. */
    if (velo_lang_debug_stopped(NULL)) {
        if (!g_dap.announced) {
            g_dap.announced = true;
            dap_dispatch_stop();
        }
    } else {
        g_dap.announced = false;
    }

    /* Poll stdin for a during-run frame: setBreakpoints (a re-set while
     * stopped), threads, continue/next/stepIn/stepOut/pause, or disconnect. */
    if (dap_input_ready(g_dap.in_fd)) {
        size_t body_len = 0;
        char *body = dap_read_frame(g_dap.in_fd, &body_len);
        if (body == NULL) {
            /* EOF mid-run: the client is gone. */
            g_dap.saw_disconnect = true;
        } else {
            dap_dispatch_request(body);
            free(body);
        }
    }
    return true;
}

static const velo_lang_debug_hooks_t g_dap_hooks = {
    .arm = dap_arm, .poll = dap_poll, .ctx = NULL};

#endif /* !defined(_WIN32) — the POSIX driver body ends here */

/* ------------------------------------------------------------------- entry */

int
velo_apps_debug_dap_run(const struct velo_ast_node *program)
{
#if defined(_WIN32)
    (void)program;
    velo_text_puts(
        "velo: --dap is POSIX-only (the DAP transport needs a stdin poll and "
        "an open_memstream capture); not available on Windows\n",
        stderr);
    return 1;
#else
    memset(&g_dap, 0, sizeof g_dap);
    g_dap.in_fd = fileno(stdin);
    g_dap.out = stdout;
    g_dap.seq = 1; /* a DAP server numbers its own messages from 1 (the spec's
                      examples do); the client still matches on request_seq. */

    /* stdout is the protocol stream: force every log line to stderr regardless
     * of --log-file, since one stray line corrupts the frame stream (§2.1). */
    velo_log_set_destination("stderr");

    /* Capture the debuggee's own `print` for the whole run so it never reaches
     * stdout, and drain it into DAP `output` events as it accumulates
     * (D3-S5's dap_drain_output, called from every poll tick plus once more
     * below). A per-dispatch handler capture nests ON TOP of this and
     * restores it, so the handler's JSON and the program's prints never mix.
     */
    g_dap.run_cap = open_memstream(&g_dap.run_cap_buf, &g_dap.run_cap_len);
    if (g_dap.run_cap == NULL) {
        /* REFUSE rather than proceed: velo_lang_print_stream() falls back to
         * the process stdout when the installed stream is NULL
         * (print_stream.h), so installing a NULL capture would route every
         * debuggee `print` onto the framed protocol stream — the exact
         * corruption §2.1 exists to prevent. A failed open_memstream is an
         * allocation failure; the honest answer is to abort the session loudly,
         * not to silently corrupt it. */
        velo_text_puts(
            "velo: --dap: could not create the program-output capture "
            "(out of memory); aborting the DAP session\n",
            stderr);
        return 1;
    }
    FILE *prev_print = velo_lang_set_print_stream(g_dap.run_cap);

    velo_lang_debug_attach(&g_dap_hooks);

    velo_lang_cell_t result = velo_lang_cell_none();
    velo_lang_type_kind_t result_kind = VELO_LT_NONE;
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_run_vm(
        (const velo_ast_node_t *)program, "main", &result, &result_kind, &diag);

    /* One more drain: velo_lang_run_vm can return with no further poll() call
     * having seen whatever was printed right at the end (dap_poll's own drain
     * only runs BETWEEN ticks, and there is no tick after the last one). */
    dap_drain_output();

    if (velo_lang_debug_attached()) {
        velo_lang_debug_detach();
    }
    (void)velo_lang_set_print_stream(prev_print);
    fclose(g_dap.run_cap);
    free(g_dap.run_cap_buf);
    g_dap.run_cap = NULL;
    g_dap.run_cap_buf = NULL;

    /* The program ran to its end (rather than the client leaving mid-run): tell
     * the client, with the real exit status now that velo_lang_run_vm returned.
     * v0's exit code is a coarse ok/fault; a program's own int result becoming
     * the exit code is a later refinement. */
    if (!g_dap.saw_disconnect) {
        dap_dispatch_run_end(rc == VELO_SUCCESS ? 0 : 1);
    }

    /* Post-run: read the client's `disconnect` (it follows terminated/exited in
     * a normal session) and answer it, unless the client already left. */
    while (!g_dap.saw_disconnect) {
        size_t body_len = 0;
        char *body = dap_read_frame(g_dap.in_fd, &body_len);
        if (body == NULL) {
            break; /* EOF: the client closed the stream without a disconnect */
        }
        dap_dispatch_request(body);
        free(body);
    }

    return rc == VELO_SUCCESS ? 0 : 1;
#endif
}
