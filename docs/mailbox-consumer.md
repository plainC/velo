<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Canonical Mailbox-Consumer Pattern

How a task should consume a stream of messages from its mailbox. This is the
one sanctioned pattern; deviating from it is how use-after-frees and
cross-thread corruption get introduced.

- **Minimal worked reference (compiled + sanitiser-clean):**
  [`tests/integration/test_mailbox_consumer_reference.c`](../tests/integration/test_mailbox_consumer_reference.c)
- **Production gold standard:** [`src/velo/lib/ptrie_writer.c`](../src/velo/lib/ptrie_writer.c)
- **Streaming variant (feeds a parser/reader):** the `velo_lisp_stream` task in
  [`src/velo/lib/lisp_session.c`](../src/velo/lib/lisp_session.c)

Prefer copying the reference over inventing a new shape. If you must inline the
pattern, follow every point below.

## Background

A task's mailbox (`velo_task_mailbox_t`) is a non-atomic ring of
`velo_message_envelope_t *` touched only by the task's owner scheduler. Messages
arrive either by the cross-thread SPSC bus or the local hand-off; in both cases
the pipeline hands the task a **heap-allocated envelope** that the task **owns
and must free**. Only messaging-tier tasks (`velo_messaging_task_header_t`) have
a mailbox — a light task has none, and `velo_task_send` rejects it. See the
"Task Header Tiers" and "Messaging — Two-Tier Pipeline" bullets of CLAUDE.md "Key Architectural Patterns" (full text: `docs/dev/architecture-patterns.md`).

## The contract

1. **Be a messaging-tier task.** Embed `velo_messaging_task_header_t` as the
   first member and initialise it with `velo_messaging_task_header_init`. Reach
   the mailbox **only** through `velo_task_mailbox_of(self)` — never assume a
   raw `velo_task_header_t` has one.

2. **Use the public mailbox API.** `velo_task_mailbox_is_empty`,
   `velo_task_mailbox_peek`, `velo_task_mailbox_pop_discard`. **Never** read or
   write `mbox->head` / `tail` / `storage` / `mask` directly — that couples you
   to the ring's internals and is exactly the anti-pattern that made the old
   `json.c` a poor example.

3. **Drain the whole mailbox on every entry, and on every exit path including
   `TERMINATING`.** Each envelope is heap-owned by the task; if you stop early
   or skip the drain on shutdown, you leak them. Drain in a `while
   (!is_empty)` loop.

4. **Copy payloads out; never alias envelope memory.** `memcpy` what you need
   into task-owned (or stack) storage *before* `pop_discard` / `free`. A pointer
   into `env->payload` is dangling the moment the envelope is freed — which can
   happen later in the same drain loop (when a value spans envelopes) or across
   a yield. "Zero-copy token into the envelope" is a use-after-free waiting to
   happen.

5. **Frame protocol events by `message_type`, not by payload structure.**
   Distinguish data from control (e.g. end-of-stream) with the envelope's
   `message_type` field, not by sniffing the bytes. A self-delimiting format
   (a single JSON document closes on `}`) is the rare exception where structure
   *is* the frame; a multi-message stream is not. Even then the carve-out is
   narrow: structure-as-frame does **not** by itself make a token that spans
   envelopes/yields resumable — the consumer has to carry the partial token in
   the task (see "Tokens that span envelopes and yields" below).

6. **Park with `VELO_TASK_BLOCK_RECEIVE` when drained.** The runtime re-queues
   the task onto its home scheduler automatically when the next message lands —
   you do **not** arrange your own wakeup. Do not busy-`YIELD` to poll an
   empty mailbox.

## The canonical loop

```c
typedef struct {
    velo_messaging_task_header_t header; /* MUST be first */
    /* ... accumulated state ... */
} my_consumer_t;

static velo_task_status_t
my_consumer_run(velo_task_header_t *self)
{
    my_consumer_t *c = VELO_CONTAINER_OF(self, my_consumer_t, header.base);
    velo_task_mailbox_t *mbox = velo_task_mailbox_of(self);

    while (!velo_task_mailbox_is_empty(mbox)) {        /* (3) drain fully   */
        velo_message_envelope_t *env = velo_task_mailbox_peek(mbox);

        switch (env->message_type) {                  /* (5) frame by type */
        case MY_MSG_DATA:
            if (env->payload_size >= sizeof(my_msg_t)) {
                my_msg_t msg;
                memcpy(&msg, env->payload, sizeof(msg)); /* (4) copy out    */
                /* ... apply msg ... */
            }
            break;
        case MY_MSG_EOF:
            /* ... record completion ... */
            break;
        default:
            break;
        }

        velo_task_mailbox_pop_discard(mbox);          /* (2) public API    */
        free(env);                                    /* (3) free envelope */
    }

    if (self->sched_state == VELO_TASK_STATUS_TERMINATING) {
        return VELO_TASK_STATUS_SUCCESS;              /* drained; exit      */
    }
    VELO_TASK_BLOCK_RECEIVE(self);                    /* (6) park           */
}
```

## Producer side

Send with `velo_task_send(sender_id, target_id, message_type, data, size)`. The
target must be a registered messaging-tier task. Frame end-of-stream as its own
`message_type` (a zero-length payload is fine — pass a valid pointer, not
`NULL`, so the internal `memcpy` is well-defined). The reference test shows both
the data and EOF sends and drives one scheduler slice per delivery.

### When the mailbox is FULL

`velo_task_send` **never blocks**, and its `bool` is not decoration: a mailbox
is a bounded queue *on purpose* (`docs/dynamic-scaling.md` — "a full queue is
backpressure, not a bug"), so a producer outrunning its consumer is refused.
**Never ignore the return, and never spin on it inside one slice.** There are
exactly two answers:

- **Park until there is room** — `velo_task_send_wait(self, target_id)`, and
  only after a refusal. It is a park, so `return` it; the producer leaves the
  ready bands entirely and the dispatch loop re-queues it when the consumer's
  drain frees a slot. A wake means *there may be room*, never *your message
  went in* (several producers share one wake and one wins the slot), so the
  resume is always "re-offer the send":

  ```c
  case ST_SEND:
      if (velo_task_send(me, peer, TYPE, &v, sizeof v)) {
          goto next;
      }
      VELO_TASK_SET_USER_STATE(self, ST_SEND);
      return velo_task_send_wait(self, peer);   /* or _timeout */
  ```

- **Yield and re-offer next slice** — the older posture, and still the right
  one in two cases. First, a **cross-core** target: `velo_task_send_wait`
  declines to park there and returns `VELO_TASK_STATUS_YIELD` (see its header
  contract for why), so a producer that may send anywhere must handle that
  return. Second, a task that has **other work to do while it waits** —
  `chan_host.c` deliberately polls rather than parks, because parking would
  sleep through the local `recv` that frees the slot it is waiting for.

Both yield the core. What the park adds is that a waiting producer stops being
dispatched at all, instead of costing a slice per retry for as long as the
consumer is behind.

The bound holds on the **cross-core** path too, and that is where a consumer's
backpressure reaches a remote producer: when the target's mailbox is full,
`velo_scheduler_dispatch_inbound` stops draining that lane and leaves the
messages in the bus, the lane backs up, and `velo_task_send` starts refusing
the sender. Nothing is dropped, and nothing overruns the ring — a consumer
that is behind is *felt*, several hops away, rather than absorbed.

## Completing: park vs. SUCCESS

The reference and `ptrie_writer` **park** (`BLOCK_RECEIVE`) and let the owner
reclaim the task during teardown (`velo_task_unregister` + drain/destroy the
mailbox). This is the safe default: the scheduler never frees a parked task.

Returning `VELO_TASK_STATUS_SUCCESS` is legal but makes the scheduler call
`velo_task_destroy` on the task — only correct for a **heap-allocated** task
that has already **published its result** somewhere the owner can read (e.g. an
atomic flag + a caller-owned result block). See `velo_lisp_job` in
`lisp_session.c` for that variant and the cross-core ownership reasoning. Do not
return `SUCCESS` from a stack-allocated task.

## Tokens that span envelopes and yields

A consumer that parses a byte stream must not assume a token arrives within
one envelope or within one run. The streaming JSON parser (`src/velo/lib/
json.c`) is the worked example (gitea #142, which closed this section's former
"Known limitation"):

- **The token in progress is task state, never a run-local.** Its kind
  (`scan_kind`), every sub-state a resume needs (a string's pending backslash,
  the hex digits a `\uXXXX` escape still owes) and its full scanned length live
  in `velo_json_task_t`. A run that drains the mailbox mid-token stops there
  (the JSON parser returns `YIELD` — its legacy busy-poll; a consumer
  following rule 6 parks with `VELO_TASK_BLOCK_RECEIVE` instead); the next run
  resumes that token *before* it reads a new byte, so the bytes already taken
  from freed envelopes are never needed again.
- **Look-ahead is a one-byte pushback in the task, not a peek into the next
  envelope.** A scalar ends only at a delimiter, which may sit in the next
  envelope or not have arrived yet. The scanner reads the delimiter like any
  other byte and hands it back (`pushback`/`has_pushback`); treating the end
  of the current envelope as the end of the scalar was what truncated it at an
  envelope boundary.
- **End of stream is framed by its own `message_type`** (rule 5): with
  `await_end` set the JSON parser finishes only at a `VELO_JSON_MSG_END`
  envelope, whose mailbox order after every data envelope makes the
  trailing-bytes verdict independent of delivery timing.
- **Token bytes are copied out as they are read** (rule 4), into a bounded
  preview buffer — no allocation, so nothing to free on termination.

`tests/unit/test_json_parser.c` pins it by parsing representative documents
every way they can be cut — every 2-way split as an envelope boundary, as a
yield, and with an empty envelope at the cut; every 3-way split with a yield
and an envelope boundary; one byte per envelope with and without a yield after
each — and asserting each parse equals the unsplit one, token by token.
