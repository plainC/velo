/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file debug_dap.h
 * @brief `velo --dap prog.velo`: the Debug Adapter Protocol server's DRIVER.
 *
 * The design of record is `docs/dap-design.md`; DEC-D3-TOPOLOGY (a) is what
 * this file drives — **one process, one thread, a third member of the
 * `debug_repl.c` family with a Content-Length framed reader where the prompt
 * was**. The whole topology:
 *
 * ```
 * velo_lang_run_vm  (blocks in velo_engine_run on the calling thread)
 *   └─ the debug controller task, queued AHEAD of the entry task
 *        └─ arm  hook: the PRE-RUN config phase (initialize/launch/
 *        │             configurationDone), blocking frame reads, no engine yet
 *        └─ poll hook: DURING the run — poll stdin for a frame, notice the end
 *             └─ velo_apps_module_command_run("dap", "main", cap, <envelope>)
 *                  └─ modules/dap/dap.velo — parses the request, prints the
 *                     reply message(s) as JSON (DEC-D3-EVENTS: the velo handler
 *                     authors every protocol byte)
 * ```
 *
 * WHAT THE DRIVER OWNS AND THE HANDLER DOES NOT: the byte stream.
 * Content-Length framing (read the headers, then EXACTLY N body bytes; write
 * `Content-Length: <len>\r\n\r\n<body>` + flush), the log stream forced off
 * stdout (protocol only), the print-stream capture so the debuggee's own
 * `print` never corrupts the stream, the server `seq` counter, the launch
 * sequencing (§6.3), and the ONE C-built shape the design allows — the
 * fixed-string error response for a handler that faulted or produced a
 * non-message (its strings are driver-owned constants, no user data to escape).
 *
 * POSIX ONLY (DEC-D3-WINDOWS): the transport is a stdin `poll()` and an
 * `open_memstream` capture. On Windows @ref velo_apps_debug_dap_run refuses
 * loudly and returns nonzero; the debuggee side (`velo --debug`) already works
 * there, so only the server transport is fenced.
 */
#ifndef VELO_APPS_DEBUG_DAP_H
#define VELO_APPS_DEBUG_DAP_H

/* Forward-declared rather than pulling in the heavy AST header: the driver only
 * hands @p program straight to velo_lang_run_vm. The typedef `velo_ast_node_t`
 * a caller holds is `struct velo_ast_node`, so a call passing one binds to this
 * prototype unchanged. */
struct velo_ast_node;

/**
 * @brief Drive @p program as a DAP server over stdio and return a process exit
 *        status (0 on a clean run, 1 on a runtime fault or a refused platform).
 *
 * @param program The compiled+merged program to debug (the caller loaded and
 *                type-checked it, and frees it after this returns). Launch-only
 *                (DEC-D3-LAUNCH): the program is the one named on the command
 *                line; v0 does not read a path out of the `launch` request.
 *
 * Reads DAP requests from `stdin` and writes responses/events to `stdout`,
 * both Content-Length framed. Blocks until the debuggee finishes and the client
 * has disconnected (or `stdin` reaches EOF).
 */
int velo_apps_debug_dap_run(const struct velo_ast_node *program);

#endif /* VELO_APPS_DEBUG_DAP_H */
