/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file chan.c
 * @brief The typed domain.velo veneer over the core value channel (see chan.h).
 *
 * Only the value<->bits conversion lives here; the channel mechanism is the
 * core
 * @ref velo_chan primitive (`src/velo/core/chan.c`).
 */

#include "velo/lang/chan.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h> /* memcpy for the float bit-reinterpret */

#include "velo/lang/crossing.h" /* velo_lang_chan_elem_is_byref */
#include "velo/lang/slot.h"     /* velo_lang_slot_is_cell */

bool
velo_lang_chan_elem_rides_envelope(velo_lang_type_kind_t slot_kind)
{
    return velo_lang_chan_elem_is_byref(slot_kind) ||
           velo_lang_slot_is_cell(slot_kind);
}

int64_t
velo_lang_chan_pack(velo_lang_value_t value, velo_lang_type_kind_t kind)
{
    int64_t bits = 0;
    switch (kind) {
    case VELO_LT_FLOAT:
        memcpy(&bits, &value.as.f,
               sizeof(bits)); /* store the float's pattern */
        break;
    case VELO_LT_BOOL:
        bits = value.as.b ? 1 : 0;
        break;
    case VELO_LT_CHAN: /* the cell's pointer (a counted reference) */
        bits = (int64_t)(intptr_t)value.as.chan;
        break;
    case VELO_LT_INT:
    case VELO_LT_ENUM: /* an enum and a char are int-represented */
    case VELO_LT_CHAR:
    default: /* the checker admits no other by-value channel element */
        bits = value.as.i;
        break;
    }
    return bits;
}

velo_lang_value_t
velo_lang_chan_unpack(int64_t bits, velo_lang_type_kind_t kind)
{
    switch (kind) {
    case VELO_LT_FLOAT: {
        double flt = 0.0;
        memcpy(&flt, &bits, sizeof(flt));
        return velo_lang_float(flt);
    }
    case VELO_LT_BOOL:
        return velo_lang_bool(bits != 0);
    case VELO_LT_CHAN:
        return velo_lang_chan_value((struct velo_chan *)(intptr_t)bits);
    case VELO_LT_INT:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR:
    default:
        return velo_lang_int(bits);
    }
}

bool
velo_lang_chan_try_recv(struct velo_chan *chan, velo_lang_value_t *out,
                        velo_lang_type_kind_t kind)
{
    int64_t bits = 0;
    if (!velo_chan_try_recv_raw(chan, &bits)) {
        return false;
    }
    *out = velo_lang_chan_unpack(bits, kind);
    return true;
}
