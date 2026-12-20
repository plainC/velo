/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file crossnote.h
 * @brief The wording of a run-time refusal at a task crossing, in ONE place.
 *
 * A PROTOCOL's implementors are an open set, so the checker cannot refuse a
 * File, Socket, Chan, shared collection or future behind a protocol value at
 * a task boundary; both backends refuse the VALUE that actually holds one,
 * at run time (DEC-741 (a), DEC-ND-6). The bytecode VM's deep copy and the
 * native copy's refusal check build the refusal text through these
 * functions, so the two cannot drift:
 *
 *   cannot cross the <edge>: protocol P holds a <leaf> at S.path (open set)
 *
 * The note is built while the walk unwinds from the refusing leaf: each
 * struct frame prepends its field (`velo_lang_cross_unwind`, `[]` for a
 * container frame) and the innermost protocol frame closes it
 * (`velo_lang_cross_close`). Names are cut at 8 bytes and the path at 8 so
 * the worst line fits a child's carried fault text
 * (VELO_LANG_FAULT_CARRY_TEXT_MAX, 104, NUL included): "cannot cross the "
 * 17 + edge <= 15 ("channel element") + ": " 2 + "protocol " 9 + 8 + " holds
 * a " 9 + leaf <= 6 + " at " 4 + 8 + ".<..>" 5 + "." 1 + path <= 8 + "
 * (open set)" 11 = 103.
 */
#ifndef VELO_LANG_CROSSNOTE_H
#define VELO_LANG_CROSSNOTE_H

#include <stdbool.h>
#include <stddef.h>

/** What a refused copy met behind a protocol value, edge-free:
 *  "protocol Shape holds a File at Op.f". Empty (what[0] == 0) = nothing. */
typedef struct {
    char what[96];
} velo_lang_cross_what_t;

/** A refusal in progress: the leaf, and the member path built outward. */
typedef struct {
    const char *leaf; /**< the refusing leaf's kind, NULL until one is met */
    velo_lang_cross_what_t note;
    size_t path_len;
    /** The member path, outermost segment first: field names joined by '.',
     *  "[]" for a container frame (`xs[].f`). Holds 8 bytes; a segment that
     *  does not fit sets path_cut and every outer one is dropped (the kept
     *  path is the stretch nearest the leaf), printed as "<..>". */
    bool path_cut;
    char path[9];
} velo_lang_cross_walk_t;

/** Start the note at the refusing @p leaf ("File", "Socket", "Chan", ...);
 *  first leaf wins. */
void velo_lang_cross_leaf(velo_lang_cross_walk_t *w, const char *leaf);

/** A container frame (List / Dict / Set element) unwinding a failed copy:
 *  the leaf sits in an element of this value. A no-op once a protocol frame
 *  has closed the note, and when no note began. */
void velo_lang_cross_container(velo_lang_cross_walk_t *w);

/** Close the note at the protocol frame: "protocol P holds a LEAF at
 *  Impl.path", @p impl the struct directly behind the protocol value. Frames
 *  above it add nothing. */
void velo_lang_cross_close(velo_lang_cross_walk_t *w, const char *proto,
                           size_t plen, const char *impl, size_t ilen);

/** One struct frame unwinding a failed copy: field @p fname of the struct
 *  @p impl is on the way to the leaf. @p proto is the static protocol type
 *  when this frame IS a protocol-typed value (the innermost such frame
 *  closes the note), NULL otherwise. */
void velo_lang_cross_unwind(velo_lang_cross_walk_t *w, const char *fname,
                            size_t flen, const char *impl, size_t ilen,
                            const char *proto, size_t plen);

/** The fault line for a refused member behind a protocol (DEC-741 (a)):
 *  names the protocol, the member (implementor.field path) and the @p edge
 *  ("spawn argument", "channel element", ...). */
void velo_lang_cross_refusal_msg(char *msg, size_t cap, const char *edge,
                                 const char *what);

/** The fault line for a refused member behind a protocol met by
 *  `x.deepcopy()` (no task boundary): "cannot deep-copy: WHAT (open set)". */
void velo_lang_deepcopy_refusal_msg(char *msg, size_t cap, const char *what);

#endif /* VELO_LANG_CROSSNOTE_H */
