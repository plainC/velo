/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file mangle.c
 * @brief The minting joint's reservation and its families (see mangle.h).
 *
 * Out of line rather than `static inline` in the header: none of this is on an
 * inner loop — the reservation runs once per lexed identifier, the temp naming
 * once per emitted loop — and one of them is a `printf`-family call. The
 * header keeps what callers must share: the spelling, the role rows, the enum.
 */
#include "velo/lang/mangle.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/mangle_reserved.h"

/* Stringify, so VELO_MANGLE_USER_PREFIX_MAX and the refusal message that quotes
 * it are ONE spelling — a message saying "at most 32" beside a cap of 24 is the
 * cheapest possible version of this file's recurring lesson. Here rather than
 * in the header: only this file needs it, and a public header does not want a
 * general-purpose stringify macro in it. */
#define VELO_MANGLE_STR_(x) #x
#define VELO_MANGLE_STR(x) VELO_MANGLE_STR_(x)

char *
velo_mangle_module_path(const char *path, size_t len, size_t *out_len)
{
    size_t dots = 0;
    for (size_t i = 0; i < len; i++) {
        dots += path[i] == '.';
    }
    size_t n = len + dots * (VELO_MANGLE_JOINT_PACKAGE_LEN - 1);
    char *out = malloc(n + 1);
    if (out == NULL) {
        return NULL;
    }
    size_t k = 0;
    for (size_t i = 0; i < len && k < n; i++) {
        if (path[i] == '.') {
            memcpy(out + k, VELO_MANGLE_JOINT_PACKAGE,
                   VELO_MANGLE_JOINT_PACKAGE_LEN);
            k += VELO_MANGLE_JOINT_PACKAGE_LEN;
        } else {
            out[k++] = path[i];
        }
    }
    out[k] = '\0';
    *out_len = k;
    return out;
}

const char *
velo_mangle_user_prefix_reason(const char *s, uint32_t len)
{
    /* ORDERED most-specific-last on purpose: every arm below assumes the ones
     * above it passed, and the message a user sees should name the FIRST thing
     * wrong rather than the subtlest. */
    if (s == NULL || len == 0) {
        return "must not be empty";
    }
    if (len > VELO_MANGLE_USER_PREFIX_MAX) {
        return "is too long (at most " VELO_MANGLE_STR(
            VELO_MANGLE_USER_PREFIX_MAX) " bytes)";
    }
    /* A C IDENTIFIER FRAGMENT, not a C identifier: the backend appends `_` and
     * then the user's own name, so what this has to be is a legal OPENING. A
     * `$` or a `-` is out for the ordinary reason — the emitted C would not
     * parse, and the error would arrive from the user's C compiler pointing at
     * generated code.
     *
     * A LETTER, and not `_`, which the first cut of this allowed. C11 7.1.3
     * reserves every identifier that opens with two underscores, and every
     * `_` followed by a capital at file scope, TO THE IMPLEMENTATION — so
     * `prefix="_"` emitted `__helper` and `prefix="_X"` emitted `_X_Point`,
     * both of them names the C standard says are not ours to mint. They
     * compile today and are exactly the class the `velo` arm below refuses for
     * the runtime: a namespace that belongs to someone else. Refusing the
     * leading `_` outright is the rule with no edge cases — `my_ns` is
     * unaffected, since only the FIRST byte is constrained. */
    if (!((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z'))) {
        return "must start with a letter (a leading '_' would mint identifiers "
               "C reserves to the implementation)";
    }
    for (uint32_t i = 1; i < len; i++) {
        char c = s[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '_')) {
            return "must hold only letters, digits and '_'";
        }
    }
    /* THE RUNTIME'S NAMESPACE, refused case-insensitively. `velo_cg*`,
     * `velo__*` and the `velo_*` API are every emitted unit's shared
     * namespace, so a user prefix that opened there could collide with a
     * runtime symbol the author never wrote and never sees — a link error
     * naming a function nobody declared, or worse, a silent bind to the wrong
     * one. Case-insensitive because `Velo_`/`VELO_` are the same reservation
     * (the macro half of that namespace is upper-case), and a rule that
     * refused only two of the sixteen spellings would read as a typo check. */
    static const char kRuntime[] = "velo";
    static const size_t kRuntimeLen = sizeof kRuntime - 1;
    if (len >= kRuntimeLen) {
        size_t i = 0;
        while (i < kRuntimeLen && (s[i] == kRuntime[i] ||
                                   s[i] == (char)(kRuntime[i] - ('a' - 'A')))) {
            i++;
        }
        if (i == kRuntimeLen) {
            return "must not start with 'velo' — that is the runtime's own C "
                   "namespace";
        }
    }
    /* THE MINTING JOINT, which nothing else would catch. A source identifier
     * cannot hold `___` (the lexer refuses it), but an attribute VALUE is a
     * string literal and never passes the lexer's identifier rule — so this is
     * the only place the reservation can be applied to it. A prefix holding
     * the joint would mint names that re-parse as another family's
     * (mangle.h's prefix-freeness property), from source that looks legal. */
    if (velo_mangle_contains_sep(s, len)) {
        return "must not hold '" VELO_MANGLE_SEP
               "' — that is the compiler's minting joint";
    }
    return NULL;
}

/* The source spelling of @p role (`VELO_MANGLE_FOR_TEMP_K` -> `"k"`). */
static const char *
velo_mangle_for_temp_role_name(velo_mangle_for_temp_role_t role)
{
    static const char *const kNames[] = {
#define VELO_MANGLE_X_ROLE_NAME(name, text) text,
        VELO_MANGLE_FOR_TEMP_ROLES(VELO_MANGLE_X_ROLE_NAME)
#undef VELO_MANGLE_X_ROLE_NAME
    };
    return (size_t)role < VELO_MANGLE_FOR_TEMP_ROLE_COUNT ? kNames[role] : "";
}

int
velo_mangle_for_temp(char *out, size_t cap, const char *base,
                     velo_mangle_for_temp_role_t role)
{
    return snprintf(out, cap, "%s" VELO_MANGLE_JOINT_INTERNAL "%s", base,
                    velo_mangle_for_temp_role_name(role));
}

int
velo_mangle_derived_task(char *out, size_t cap, const char *decl_text,
                         uint32_t decl_len, uint16_t mod_id, const char *role)
{
    return snprintf(out, cap, "%.*s" VELO_MANGLE_JOINT_INTERNAL "%s%u",
                    (int)decl_len, decl_text, role, (unsigned)mod_id);
}
