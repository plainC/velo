/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file chan.h
 * @brief The typed `domain.velo` veneer over the core value channel.
 *
 * The channel MECHANISM (the FIFO, the wake future, the pool) is the core
 * primitive @ref velo_chan (`velo/chan.h`) — shared by the bytecode VM, the
 * native codegen runtime, AND native C module tasks, so a C coroutine and velo
 * code talk over ONE channel. This header adds only the two functions that
 * convert a typed `velo_lang_value_t` to/from the channel's raw 64-bit slot by
 * the channel's STATIC element kind (`Chan[T]` is homogeneous, so no runtime
 * tag is stored). The raw ops (`velo_chan_send_raw` / `velo_chan_try_recv_raw`
 * / …) are the core API; the native backend uses them directly.
 *
 * A BY-REFERENCE element (str / list / set / dict / struct / sum / protocol)
 * does not fit an untagged 64-bit slot, so it does NOT go through the two
 * pack/unpack functions here: the sender deep-copies it into a transferable
 * region (native) or a standalone pool holder (VM) and the slot carries a
 * pointer to that {value, storage} envelope, which the receiver adopts. Each
 * backend owns its own envelope layout; what they must agree on is only WHICH
 * element types take that path — that is velo_lang_chan_elem_is_byref
 * (velo/lang/crossing.h: the channel-element cells of the shared crossing
 * table), the single definition both the compiler and the VM
 * read.
 */
#ifndef VELO_LANG_CHAN_H
#define VELO_LANG_CHAN_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/chan.h"      /* struct velo_chan + the raw channel ops */
#include "velo/lang/type.h" /* velo_lang_type_kind_t (send/recv element kind) */
#include "velo/lang/value.h" /* velo_lang_value_t */

/** Whether @p t (a node's recorded static type) is a REQUEST channel,
 * `Chan[Req, Resp]`: a channel whose slot carries a call cell
 * with a reply future (velo/lang/reqchan.h) rather than the bare element. The
 * checker encodes it as a CHAN whose `key` is the reply type (a plain
 * `Chan[T]` has none); THE ONE PREDICATE the VM compiler and the C backend's
 * gate and emitters read, so they cannot disagree on which channels take the
 * call-cell path. The request element stays `elem`, so every element reader
 * (`velo_lang_chan_elem_is_byref`, the crossing cells) is unchanged. */
static inline bool
velo_lang_chan_type_is_request(const velo_lang_type_t *t)
{
    return t != NULL && t->kind == VELO_LT_CHAN && t->key != NULL;
}

/** Whether a channel element whose operand-stack SLOT kind is @p slot_kind
 * (velo_lang_slot_kind_of_type of the element's static type, the kind every
 * VM channel mover's arg carries) travels in an ENVELOPE (a pointer in the
 * raw slot) rather than as packed bits: a by-reference element
 * (velo_lang_chan_elem_is_byref, the E7 COPY cells -- an `@extern` handle
 * among them: its slot kind HANDLE reads its static type's STRUCT row,
 * crossing.c) or a two-slot CELL that is not one: an
 * unrecorded element (ANY, an untyped unit-test fixture: copied by its
 * runtime tag under a NULL type) and a VAR, and would an ERRUNION, which the
 * checker refuses. A cell's 16-byte {tag, payload} pair fits no untagged 64-bit
 * slot, and the envelope's copy is TYPE-directed, so a handle's foreign
 * pointer is shared, as on a spawn. THE ONE predicate the VM's
 * channel movers (send, recv, for-next, ask, the request recv) and the
 * compiler's element-type baking (chan_type_arg) read, so the arm always finds
 * the type it copies by. */
bool velo_lang_chan_elem_rides_envelope(velo_lang_type_kind_t slot_kind);

/** Pack a SCALAR @p value into a channel's raw 64-bit slot by the channel's
 * static element kind @p kind (VELO_LT_INT / _FLOAT / _BOOL / _ENUM / _CHAR,
 * the last two int-represented, or VELO_LT_CHAN:
 * the channel's pointer, whose reference the caller counts): the payload is
 * stored untagged. The VM's CHAN_SEND pushes the result through
 * velo_chan_send_reserved_raw (the slot was reserved first)
 * and the request channel's call cell (velo/lang/reqchan.h) carries the same
 * bits beside its reply; a by-reference element
 * (velo_lang_chan_elem_is_byref) bypasses this and sends its envelope
 * pointer instead. */
int64_t velo_lang_chan_pack(velo_lang_value_t value,
                            velo_lang_type_kind_t kind);

/** The inverse of velo_lang_chan_pack: rebuild a tagged scalar from @p bits
 * by @p kind. */
velo_lang_value_t velo_lang_chan_unpack(int64_t bits,
                                        velo_lang_type_kind_t kind);

/** If @p chan holds a value, pop the oldest into @p out (rebuilt as a tagged
 *  value from @p kind, the channel's STATIC element kind — VELO_LT_INT / _FLOAT
 *  / _BOOL / _ENUM / _CHAR (int-represented) / _CHAN) and return true; else
 * return false (the caller must park). Scalar or channel elements only,
 * mirroring velo_lang_chan_pack. */
bool velo_lang_chan_try_recv(struct velo_chan *chan, velo_lang_value_t *out,
                             velo_lang_type_kind_t kind);

#endif /* VELO_LANG_CHAN_H */
