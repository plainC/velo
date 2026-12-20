/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file platform.h
 * @brief Internal platform translation layer for compiling across Linux,
 * macOS and Windows (MSVC).
 *
 * @details This header acts as a private compile-time translation bridge. It
 * normalizes toolchain discrepancies, operating system behaviors, and
 * compiler-specific keywords (e.g., thread-local storage flags, inline
 * directives) into unified project-wide tokens.
 *
 * @note CRITICAL ARCHITECTURAL GUARDRAILS & CHECKPOINT CRITERIA:
 * To preserve clean decoupling and fast compile times, compliance with the
 * following "KEEP" rules is mandatory for this module.
 *
 * 1. INTERNAL-ONLY CONSUMPTION CRITERION (Implementation Scope)
 *    - KEEP THIS FILE ENCAPSULATED. It must ONLY be included inside source
 *      files (`.c`) or private implementation headers.
 *    - FORBIDDEN: Including this file inside public domain headers (like
 *      types.h or macros.h).
 *      Public headers must remain perfectly platform-agnostic to prevent
 *      OS-specific symbols from polluting the global namespace.
 *
 * 2. STRUCTURAL MINIMALISM CRITERION (Feature Flags Over Wrapping)
 *    - KEEP macros focused on direct, keyword-level substitutions
        (e.g., compiler attributes) or lightweight conditional blocks.
 *    - FORBIDDEN: Generating massive, convoluted code abstraction wrappers or
 *      object-oriented v-tables for native system APIs here. If a subsystem
 *      requires heavy OS abstraction (e.g., file I/O or advanced threading),
 *      design a dedicated `velo_scheduler.c` module instead.
 *
 * 3. TRANSPARENT COMPILER INTERROGATION (Standard Environment Flags)
 *    - Target detection MUST rely strictly on industry-standard,
 *      compiler-predefined environmental defines (e.g., `_WIN32`, `__linux__`).
 *    - Do not invent custom build-system target flags unless standard detection
 *      is mathematically impossible.
 *
 * 4. SYSTEM HEADER LEAKAGE CONTROL (Lean Dependencies)
 *    - When including native OS tracking headers (e.g., <windows.h>), always
 *      employ defensive switches (e.g., `WIN32_LEAN_AND_MEAN`) to trim dead
 *      compiler weight and speed up compilation.
 */

#ifndef VELO_PLATFORM_H
#define VELO_PLATFORM_H

/* ========================================================================== */
/* OS TARGET DETECTION & CORE INCLUSIONS                                      */
/* ========================================================================== */

#if defined(_WIN32) || defined(_WIN64)
#define VELO_PLATFORM_WINDOWS 1
#ifndef WIN32_LEAN_AND_MEAN
/* Drops rarely-used Windows SDK API components */
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__linux__) || defined(__gnu_linux__)
#define VELO_PLATFORM_LINUX 1
#include <pthread.h>
#include <unistd.h>
#elif defined(__APPLE__) && defined(__MACH__)
#define VELO_PLATFORM_MACOS 1
#include <pthread.h>
#include <unistd.h>
#else
#error "Current operating system target is not supported by Velo."
#endif

/* The thread-local storage qualifier lives in velo/macros.h as
 * VELO_THREAD_LOCAL: public headers need it but must not include this
 * internal header. Keep TLS spelling there, not here. */

#endif /* VELO_PLATFORM_H */
