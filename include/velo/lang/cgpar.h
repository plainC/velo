/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgpar.h
 * @brief The emitted side of velo_par_fill (velo/lang/par_fill.h): one
 *        chunk run under its own fault slots, and the caller's re-raise.
 *
 * The fault slots (the error latch binding, the site, the message) are
 * thread-locals of cgrt.h, one copy per translation unit, so the runtime
 * cannot read them: the emitted `run` callback swaps them around each chunk
 * (a helper thread's slots still name the last task that ran there) and
 * copies a fault into the record, and the caller latches the record on its
 * own slots, where the sequential loop's fault would have landed.
 */
#ifndef VELO_LANG_CGPAR_H
#define VELO_LANG_CGPAR_H

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h> /* malloc / free: the emitted worker (codegen_par.c) */
#include <string.h>

#include "velo/arena.h" /* the emitted worker's own arena */
#include "velo/lang/cgrt.h"
#include "velo/lang/par_fill.h"
#include "velo/types.h" /* velo_error_code_t */

_Static_assert(VELO_PAR_FAULT_MSG_MAX == VELO_CG_FAULT_MSG_MAX,
               "a chunk's fault record carries a whole message");

/** The slots a chunk run displaced. */
typedef struct velo_cgpar_tls {
    int32_t site;
    const char *msg;
    velo_error_code_t *err;
    char buf[VELO_CG_FAULT_MSG_MAX];
} velo_cgpar_tls_t;

/** Save this thread's slots into @p s, clear them and bind @p err. */
static inline void
velo_cgpar_enter(velo_cgpar_tls_t *s, velo_error_code_t *err)
{
    s->site = tl_velo_cg_fault_site;
    s->msg = tl_velo_cg_fault_msg;
    s->err = tl_velo_cg_err;
    if (s->msg == tl_velo_cg_fault_msgbuf) {
        memcpy(s->buf, tl_velo_cg_fault_msgbuf, sizeof s->buf);
    }
    velo_cgsite_reset();
    velo_cgmsg_reset();
    velo_cgerr_bind(err);
}

/** Copy a fault (@p err not VELO_SUCCESS) into @p f, restore the slots
 *  saved in @p s. @return whether the chunk ran clean. */
static inline bool
velo_cgpar_leave(velo_cgpar_tls_t *s, velo_error_code_t err,
                 velo_par_fault_t *f)
{
    bool ok = err == VELO_SUCCESS;
    if (!ok) {
        memset(f, 0, sizeof *f);
        f->code = (int32_t)err;
        f->site = tl_velo_cg_fault_site;
        const char *m = tl_velo_cg_fault_msg;
        if (m == tl_velo_cg_fault_msgbuf) {
            memcpy(f->msg, m, sizeof f->msg);
            f->msg[sizeof f->msg - 1] = '\0';
        } else {
            f->lit = m;
        }
    }
    tl_velo_cg_fault_site = s->site;
    if (s->msg == tl_velo_cg_fault_msgbuf) {
        memcpy(tl_velo_cg_fault_msgbuf, s->buf, sizeof s->buf);
    }
    tl_velo_cg_fault_msg = s->msg;
    tl_velo_cg_err = s->err;
    return ok;
}

/** Latch the record @p f as this thread's fault, first-wins, on @p err
 *  (NULL: an infallible caller). */
static inline void
velo_cgpar_raise(velo_error_code_t *err, const velo_par_fault_t *f)
{
    if (err != NULL && *err == VELO_SUCCESS) {
        *err = (velo_error_code_t)f->code;
    }
    velo_cgsite(f->site);
    if (f->lit != NULL) {
        velo_cgmsg(f->lit);
    } else if (f->msg[0] != '\0') {
        velo_cgmsgf("%s", f->msg);
    }
}

#endif /* VELO_LANG_CGPAR_H */
