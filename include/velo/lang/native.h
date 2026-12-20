/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native.h
 * @brief domain.velo native (C) builtin function registry.
 *
 * A builtin like `len`, `str`, `sqrt`, or `min` is a row in a fixed table, not
 * a dedicated opcode: the compiler resolves a call to a table index and emits a
 * single @c VELO_OP_CALL_NATIVE, the VM invokes the
 * C function through the table, and the
 * type checker reads the row's argument/return descriptor. Adding a math
 * function is one table row + a small C wrapper — no
 * lexer/parser/opcode/checker change.
 */
#ifndef VELO_LANG_NATIVE_H
#define VELO_LANG_NATIVE_H

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/cgstr.h"
#include "velo/lang/mangle.h" /* the joint the hidden rows' names use */
#include "velo/lang/mangle_reserved.h"
#include "velo/lang/render.h" /* the walker: desc, ops, sink */
#include "velo/lang/slot.h"   /* velo_lang_slot_is_cell / velo_lang_cell_of */
#include "velo/lang/string.h"
#include "velo/lang/type.h" /* velo_lang_type_kind_t (the arg kinds) */
#include "velo/lang/value.h"
#include "velo/types.h" /* velo_error_code_t */

struct velo_cgkeyed_ops;      /* the keyed-ops record (native ctx, cgkeyed.h) */
struct velo_offload_job;      /* an offload row's job (velo/offload.h) */
struct velo_lang_file_pool;   /* open()/stdin() mint into it (native ctx). */
struct velo_lang_dict_pool;   /* the Dict merge mints into it (native ctx). */
struct velo_lang_set_pool;    /* the Set algebra mints into it (native ctx). */
struct velo_lang_array_pool;  /* from_le_bytes mints into it (native ctx). */
struct velo_lang_socket_pool; /* connect()/listen() mint into it (native ctx).
                               */

/**
 * @brief A row's CAPABILITY CLASS: which part of the world a call reaches
 *        (docs/testing-dream.md 5.4), a set of these bits.
 *
 * Every row names at least one; @ref VELO_NAT_USES_NONE says it reaches
 * nothing outside the program, so a row left at zero is UNCLASSIFIED and the
 * `native_uses_classified` gate refuses it. An operation on a handle carries
 * the handle's class (a File is `fs`, a Socket `net`); a row taking either
 * carries both, and the `uses` fact narrows it by the argument's type
 * (velo/lang/uses.h). The task's own streams (`print`, `stdin()`) are not a
 * class: a task's stdio is the caller's, not the world's.
 */
enum {
    VELO_NAT_USES_NONE = 1u << 0,    /**< reaches nothing outside */
    VELO_NAT_USES_FS = 1u << 1,      /**< files, directories, the cwd */
    VELO_NAT_USES_NET = 1u << 2,     /**< sockets, TLS */
    VELO_NAT_USES_PROC = 1u << 3,    /**< child processes, signals, exit */
    VELO_NAT_USES_CLOCK = 1u << 4,   /**< the wall or monotonic clock */
    VELO_NAT_USES_ENTROPY = 1u << 5, /**< the OS random source */
    VELO_NAT_USES_ENV = 1u << 6,     /**< the environment and arguments */
    VELO_NAT_USES_EXTERN = 1u << 7   /**< foreign C code (`@extern`) */
};
_Static_assert(VELO_NAT_USES_EXTERN <= UINT8_MAX,
               "velo_lang_native_t::uses is a uint8_t: widen it for a ninth "
               "class");

/**
 * @brief What a call of a row can do that a CONCURRENT copy of it could
 *        observe or disturb: the row's part of the `touches` effect
 *        (velo/lang/touches.h), a set of these bits.
 *
 * Every row names at least one; @ref VELO_NAT_TOUCHES_NONE says the call
 * computes from its arguments alone. A row left at zero is UNFILLED: the
 * effect reads it as `dynamic` (it fails closed) and the
 * `native_touches_filled` gate refuses it. Distinct from the capability
 * class above, which says what part of the world a call reaches, not whether
 * two calls race: a logger's level reaches nothing outside but is shared.
 */
enum {
    VELO_NAT_TOUCHES_NONE = 1u << 0,  /**< computes from its arguments */
    VELO_NAT_TOUCHES_IO = 1u << 1,    /**< stdio, files, sockets, the env */
    VELO_NAT_TOUCHES_TLS = 1u << 2,   /**< a TLS connection */
    VELO_NAT_TOUCHES_CLOCK = 1u << 3, /**< the value depends on when */
    /** Process state the effect has no member for (the debugger's tables,
     *  the runtime's switches): reported as `dynamic`. */
    VELO_NAT_TOUCHES_STATE = 1u << 4
};
_Static_assert(VELO_NAT_TOUCHES_STATE <= UINT8_MAX,
               "velo_lang_native_t::touches is a uint8_t: widen it for a "
               "ninth bit");

/** Argument constraint the type checker enforces on every argument. */
typedef enum velo_nat_arg {
    VELO_NAT_ARG_ANY,    /**< any value. */
    VELO_NAT_ARG_NUMBER, /**< int/float (bool too, once bool is numeric). */
    /** int ONLY — not float, not bool, not char/enum. Exists for a native
     *  whose C function reads the value as an integer and would otherwise
     *  silently accept a float: NUMBER admits one, the VM then reads
     *  `.as.i` (the double's BIT PATTERN) while the C backend converts the
     *  VALUE, and the two backends disagree. Measured before this existed:
     *  `popcount(3.5)` gave 3 on the VM and 2 natively. */
    VELO_NAT_ARG_INT,
    VELO_NAT_ARG_BOOL,    /**< bool exactly — int/char/enum are int-represented
                               but a C function typed _Bool must not receive
                               them (the deferred-gate natives). */
    VELO_NAT_ARG_SCALAR,  /**< int/float/bool/str, no None (int()/float()). */
    VELO_NAT_ARG_STRABLE, /**< int/float/bool/None/str (str()). */
    VELO_NAT_ARG_STRING,  /**< str (upper/find/…). */
    VELO_NAT_ARG_STR_OR_CHAR, /**< str OR char (the classification methods,
                                 isdigit/…; a str method-dispatched receiver or
                                 a char one). */
    VELO_NAT_ARG_LEN,         /**< list or string (len()). */
    VELO_NAT_ARG_FILE,        /**< a File (close()). */
    VELO_NAT_ARG_CLOSE,       /**< a File or a Socket (close()). */
    VELO_NAT_ARG_SOCKET,      /**< a Socket (connect/listen/send). */
    /** A struct instance (`id()`). Not an opaque `@extern` handle: its identity
     *  is a foreign pointer this runtime does not own. */
    VELO_NAT_ARG_STRUCT,
    /** A hashable scalar (`hash()`): int/bool/char/enum/str. NOT float (its
     *  ±0.0/NaN bit patterns break the hash/eq contract — the same reason
     *  Set[float] is rejected). A struct is hashable through its own `__hash__`
     *  method (`x.__hash__()`), so it does not reach the builtin. */
    VELO_NAT_ARG_HASHABLE,
    /** `format(value, spec)`'s two POSITIONAL constraints — the first native
     *  whose arguments differ by position rather than sharing one rule
     *  (check_native_call's per-arg loop reads @c i for this one kind only):
     *  arg 0 (the value) is int/float/str; arg 1 (the spec) is a str.
     *  See docs/string-interpolation.md. */
    VELO_NAT_ARG_FORMAT_SPEC,
    /** A PARKING row's arguments: validated by the park kind's own rule, not
     *  by one constraint shared across positions. Every parking row takes an
     *  opaque `@extern` handle first and then something the row alone decides
     *  (a `Socket`, a `str`, an `int`), so one @c arg_kind could only say
     *  "ANY" -- and ANY is exactly the answer `check_native_task` refuses to
     *  accept for a declaration it cannot otherwise check. See
     *  @ref velo_nat_park_t. */
    VELO_NAT_ARG_PARK,
    /** A plain `Chan[int]` (not a request channel), passed as the
     *  `struct velo_chan *` both backends hold, an `int` at each bit of
     *  @c int_args (`signals.catch(ch, sig)`). */
    VELO_NAT_ARG_CHAN_INT,
    /** An `int` first, then `str`s, an `int` at each bit of @c int_args
     *  (`logging`'s record and configure rows: a level, then spans, and
     *  configure's message bound last). */
    VELO_NAT_ARG_INT_THEN_STRING,
    /** A `File` first, then `str`s, an `int` at each bit of @c int_args (the
     *  `fs` handle rows: `seek(f, pos)`). */
    VELO_NAT_ARG_FILE_FIRST,
    /** Arguments typed by the call's own checker arm, never by a
     *  declaration (the bytes conversions, typecheck_call_bytesconv.c: an
     *  Array of ANY storage format, or a format id and bytes), so
     *  `check_native_task` refuses a declaration of such a row. */
    VELO_NAT_ARG_ARRAY,
    /** A `File`, an `int`, then an Array of any format (`fs.read_into`): its
     *  declaration's Array parameter is typed per call by the same checker
     *  arm. */
    VELO_NAT_ARG_FILE_INT_ARRAY,
    /** Each argument typed by the row's `@native` declaration: `int`,
     *  `float`, `bool`, `str`, `bytes`, or an Array or Tensor of the format
     *  and rank its letter names (`mut` too), per the row's @c decl_args.
     *  The C function takes each in the C backend's own form (`int64_t`,
     *  `double`, `bool`, `struct velo_cgstr *`, `velo_cgarray *`: an array
     *  by its storage, which a `mut` parameter's callee may write in place),
     *  the VM's fn the value (an array's `struct velo_lang_array *`). First
     *  reader: `zlib`'s rows, a stream's state an `Array[U8]`
     *  (docs/zlib-design.md section 3).
     *  Each position is held to the row's @c decl_args letter, and a
     *  declaration binds the row only inside the row's own standard module.
     */
    VELO_NAT_ARG_DECLARED
} velo_nat_arg_t;

/** Return type the checker assigns to a call. */
typedef enum velo_nat_ret {
    VELO_NAT_RET_INT,          /**< always int. */
    VELO_NAT_RET_FLOAT,        /**< always float. */
    VELO_NAT_RET_STR,          /**< always str. */
    VELO_NAT_RET_BOOL,         /**< always bool. */
    VELO_NAT_RET_NONE,         /**< always None (a side-effecting builtin). */
    VELO_NAT_RET_SAME_NUM,     /**< int if every arg is int, else float. */
    VELO_NAT_RET_FILE,         /**< always a File (stdin() — infallible). */
    VELO_NAT_RET_FILE_EU,      /**< `File ! IoError` — a fallible open: the
                                  checker types the call as an error union
                                  against the ambient synthesized IoError
                                  (docs/lang/error-model.md's builtin arc). */
    VELO_NAT_RET_SOCKET,       /**< always a Socket (accept()).          */
    VELO_NAT_RET_SOCKET_EU,    /**< `Socket ! IoError` — fallible
                                    connect()/listen(): the same expected/
                                    fault split as FILE_EU. */
    VELO_NAT_RET_CHAR,         /**< always a char (code point) — char(). */
    VELO_NAT_RET_RECV,         /**< a new Set or Dict of the first
                                    argument's kind and types (the Set
                                    algebra, the Dict merge; its checker arm
                                    types the call, never this row). */
    VELO_NAT_RET_INT_EU_STR,   /**< int for every overload EXCEPT a str arg,
                                    which is `int ! ValueError` — the parse
                                    can fail EXPECTEDLY (int(s)). */
    VELO_NAT_RET_FLOAT_EU_STR, /**< float; a str arg is
                                   `float ! ValueError` (float(s)). */
    VELO_NAT_RET_INT_EU_IO     /**< `int ! IoError` -- sock_write():
                                   a real send failure is EXPECTED,
                                   like FILE_EU/SOCKET_EU, but against the
                                   SAME ambient IoError those already use (not
                                   a third error family) -- unlike them, the
                                   arg[0] "address attempted" that FILE_EU/
                                   SOCKET_EU render into the error's path
                                   field is a Socket here, not a str/int, so
                                   the path is always the empty string (see
                                   vm.c's CALL_NATIVE eu-construction). */
    ,
    /** A PARKING row's return: the declared `-> T ! TlsError` union, validated
     *  by the park kind's own rule (@ref velo_nat_park_t). NOT one of the
     *  `*_EU` kinds above, and the difference is structural rather than
     *  cosmetic: those name an AMBIENT error the checker synthesizes for a
     *  BARE builtin, while a parking row is reached only through a `@native`
     *  declaration whose own signature already carries the union -- so the
     *  error struct is an ordinary program declaration (`error struct
     *  TlsError` in `stdlib/tls.velo`) and the call's type comes from the
     *  declaration, never from this row. */
    VELO_NAT_RET_PARK,
    /** A new Array, its format the call's recorded type
     *  (`Array[fmt].from_le_bytes(b)`). */
    VELO_NAT_RET_ARRAY,
    /** always `bytes`, minted as @ref VELO_NAT_RET_STR mints a str (the C
     *  function takes the arena first). */
    VELO_NAT_RET_BYTES,
    /** A NEW Array or Tensor of the declared return type, held to the row's
     *  @c decl_ret letter (a @ref VELO_NAT_ARG_DECLARED row only). The VM's
     *  fn mints it in `ctx->arrays`; the C function takes the arena first
     *  and returns a `velo_cgarray *` minted there, a compact row-major
     *  block. */
    VELO_NAT_RET_DECLARED_ARRAY
} velo_nat_ret_t;

/**
 * @brief Does a row's operation PARK the calling task, and as which operation?
 *
 * THE JOINT BOTH BACKENDS AGREE ON. A parking builtin cannot
 * be an ordinary registry call: the VM would have to suspend in the middle of
 * @c VELO_OP_CALL_NATIVE (it cannot -- a native `fn` returns a value, not an
 * outcome) and the C backend would have to `return VELO_TASK_IO_WAIT` from
 * inside an expression (it cannot -- there is no plain C symbol for a task that
 * parks). So each parking row is BESPOKE on both sides: the compiler emits
 * @c VELO_OP_TLS_STEP with the kind below instead of a CALL_NATIVE, and the C
 * backend's `emit_async_tls_park` emits a state machine. The row is still the
 * one place the operation is NAMED, which is what keeps the two arms from
 * drifting apart on WHICH calls park -- the alternative, a name test in each
 * backend, is the gate/emitter divergence shape this project pays most for.
 *
 * TWO OF THE FIVE KINDS NEVER ACTUALLY WAIT (`accept_tls` / `connect_tls`),
 * and they ride this same field on purpose. What makes a row bespoke is not the
 * waiting but the BESPOKE LOWERING, and these two need exactly the same two
 * things the parking three do: a velo `Socket` turned into a descriptor inside
 * C, and an error-union VALUE built from `velo_tls_error_string()` (which no
 * direct-call row can do -- the C backend's `@native` convention passes only
 * the user arguments, with no arena and no fault latch, and a union needs
 * both). Giving them a second joint would mean two places for each backend to
 * recognise a `tls` operation, which is the gate/emitter drift shape. The cost
 * is that a task whose only `tls` call is an `accept_tls` still lowers as a
 * state machine; it is about to hand-shake anyway.
 *
 * A row of a TLS kind is therefore NEVER invoked through @c fn (the
 * rows point it at a loud refusal rather than at NULL, so a future caller that
 * routes one here fails with a message instead of a null dereference), and its
 * @c cname is NULL for the same reason the polymorphic rows' is: the C backend
 * emits its own arm. @c cheader is still carried, because the generated C does
 * need the shim's declarations in scope.
 */
typedef enum velo_nat_park {
    /* THE VALUES ARE MIRRORED as plain ints by velo_tlslang_op_name
     * (velo/lang/tlslang.h), which the GENERATED C reaches and this header
     * deliberately does not: a `TlsError`'s `msg` must read the same on both
     * backends, and that function is its one spelling. Renumbering here means
     * renumbering there. */
    VELO_NAT_PARK_NONE = 0, /**< an ordinary, synchronous row. */
    /** `accept_tls(ctx, s)` -> `TlsConn ! TlsError`. Does NOT itself wait. */
    VELO_NAT_PARK_TLS_ACCEPT,
    /** `connect_tls(ctx, s, host)` -> `TlsConn ! TlsError` (test-only). Does
     *  NOT itself wait. */
    VELO_NAT_PARK_TLS_CONNECT,
    /** `handshake_tls(c)` -> `bool ! TlsError`. PARKS until established. */
    VELO_NAT_PARK_TLS_HANDSHAKE,
    /** `read_tls(c, max)` -> `str ! TlsError`. PARKS. */
    VELO_NAT_PARK_TLS_READ,
    /** `write_tls(c, data)` -> `int ! TlsError`. PARKS. */
    VELO_NAT_PARK_TLS_WRITE,
    /** A blocking call run on the offload pool (velo/offload.h,
     *  docs/file-api-design.md 7.1) where it is a FILE PARK SITE
     *  (velo/lang/file_park_plan.h), and in place through @c fn / @c cname
     *  everywhere else. NOT bespoke: the row's @ref velo_lang_offload_ops_t
     *  is the whole lowering, one generic arm per backend. */
    VELO_NAT_PARK_OFFLOAD,
    /** `regex._run_text`: a match run on the task's own thread a quantum at
     *  a time, the task YIELDING between two (docs/regex-budget-design.md),
     *  where it is a park site (velo/lang/file_park_plan.h), and in place
     *  through @c fn / @c cname everywhere else. Its @ref
     *  velo_lang_offload_ops_t carries a @c step and no @c body; the site
     *  plan, the task's slot and both backends' arms are the OFFLOAD kind's,
     *  a yield in place of the wait on the job. */
    VELO_NAT_PARK_REGEX
} velo_nat_park_t;

/** @brief Does a row of park kind @p park lower through its
 *  velo_lang_offload_ops_t at a park site (OFFLOAD, or REGEX's steps)? */
static inline bool
velo_nat_park_has_site(velo_nat_park_t park)
{
    return park == VELO_NAT_PARK_OFFLOAD || park == VELO_NAT_PARK_REGEX;
}

/** @brief Is @p park one of the TLS parking kinds?
 *  Read wherever a caller needs "does this row park at all" rather than which
 *  operation it is -- the compiler's opcode arm, the C gate's admission. */
static inline bool
velo_nat_park_is_tls(velo_nat_park_t park)
{
    return park >= VELO_NAT_PARK_TLS_ACCEPT && park <= VELO_NAT_PARK_TLS_WRITE;
}

/** @brief Is @p park one of the TLS kinds that actually WAITS on a descriptor
 *  (handshake / read / write)? `accept_tls`/`connect_tls` are park POSITIONS
 *  but never wait. Read where a task's IO_WAITER flag and io manifest are
 *  decided (codegen_async_top.c's node_has_socket_park and its
 *  node_is_tls_wait_park_of) -- declaring a task an fd waiter that never waits
 *  is a claim nothing should have to trust. */
static inline bool
velo_nat_park_is_tls_wait(velo_nat_park_t park)
{
    return park == VELO_NAT_PARK_TLS_HANDSHAKE ||
           park == VELO_NAT_PARK_TLS_READ || park == VELO_NAT_PARK_TLS_WRITE;
}

/** @brief How many operands a TIMED call of @p park takes before its one
 *  `timeout=<duration>` keyword: 1 for handshake, 2 for read and write, 0 for
 *  a kind that takes no timeout. The one spelling of that shape, read by the
 *  checker (check_tls_timed_call), the C gate (tls_park_bind_ok) and the
 *  escape walk (escape.c's timed_operands). */
static inline size_t
velo_nat_park_timed_operands(velo_nat_park_t park)
{
    return park == VELO_NAT_PARK_TLS_HANDSHAKE ? 1
           : park == VELO_NAT_PARK_TLS_READ || park == VELO_NAT_PARK_TLS_WRITE
               ? 2
               : 0;
}

struct velo_lang_native_ctx;

/**
 * @brief How a @ref VELO_NAT_PARK_OFFLOAD row runs at a park site.
 *
 * Four steps over one context (velo/lang/cgoffload.h holds it while the
 * task waits), and an optional holder for the job: @c prepare on the task's
 * thread copies what the call needs out of its arguments (a duplicate
 * descriptor, the bytes of a str) and may answer it there; @c body runs the
 * blocking part on a helper, touching only the context; @c finish, back on the
 * task's thread, turns the context into the row's result; @c free releases the
 * context. @c hold lets the call's object (a File) hold the job while it runs,
 * so an operation after a cancel settles it first. A row that STEPS
 * (@ref VELO_NAT_PARK_REGEX) has a @c step in place of @c body and @c hold:
 * its task runs it a quantum at a time on its own thread and yields between
 * two. The VM calls the function pointers; the emitted C calls the @c c*
 * names, declared in the row's @c cheader, with the same signatures as
 * velo_fslang_read_at_prepare and its siblings (velo/lang/fslang.h).
 */
typedef struct velo_lang_offload_ops {
    /** The VM's prepare: NULL only out of memory. */
    void *(*prepare)(const velo_lang_value_t *args, size_t argc);
    /** The VM's finish: the row's result into @p out, as @c fn would. */
    bool (*finish)(struct velo_lang_native_ctx *ctx, void *octx,
                   velo_lang_value_t *out);
    /** The blocking part, on a helper (velo_offload_body_fn). */
    void (*body)(struct velo_offload_job *job, void *octx);
    /** Frees the context (velo_offload_free_fn). */
    void (*free)(void *octx);
    /** Lets the call's object hold its job (velo_lang_offload_hold_fn), or
     *  NULL when the task's slot alone holds it. */
    void (*hold)(void *octx, struct velo_offload_job *job);
    /** One quantum on the task's own thread (velo_lang_offload_step_fn),
     *  for a row that steps instead of running @c body on the pool (then
     *  NULL, as @c hold is), or NULL. */
    bool (*step)(void *octx);
    /** The call may wait for a descriptor to turn readable on its task's
     *  thread instead (velo_lang_offload_waits): its task is then an fd
     *  waiter. */
    bool waits_readable;
    const char *cprepare; /**< `void *(<args>, velo_error_code_t *)` */
    const char *cfinish;  /**< `<ret>(velo_arena_t *, void *)` */
    const char *cbody;    /**< @c body's name */
    const char *cfree;    /**< @c free's name */
    const char *chold;    /**< @c hold's name, or NULL */
    const char *cstep;    /**< @c step's name, or NULL */
} velo_lang_offload_ops_t;

/** Run context threaded into a native call: the string pool (for builtins that
 * build strings), the file pool (for open()/stdin()), and an error slot. */
typedef struct velo_lang_native_ctx {
    velo_lang_string_pool_t *strings;
    /** Set by a FALLIBLE builtin (VELO_NAT_RET_FILE_EU/_SOCKET_EU) when its
     * failure is the EXPECTED kind (the open itself failed — not a bad
     * argument, not OOM): the VM then constructs the builtin error VALUE
     * (IoError) from
     * @c error + the path argument instead of faulting the task. */
    bool expected;
    struct velo_lang_file_pool *files; /**< For open()/stdin(); may be NULL. */
    struct velo_lang_set_pool *sets;   /**< a new Set (the Set algebra); may be
                                            NULL. */
    struct velo_lang_dict_pool *dicts; /**< a new Dict (the Dict merge); may
                                            be NULL. */
    struct velo_lang_socket_pool *sockets; /**< connect()/listen(); may be NULL.
                                            */
    struct velo_lang_array_pool *arrays;   /**< from_le_bytes; may be NULL. */
    /** Each argument's STATIC type kind (borrowed, length == argc), so a
     * conversion (str/int/float) or a numeric builtin (abs/sqrt/min/…) reads an
     * argument by type not the runtime tag (de-box A/D). NULL when a caller
     * supplies none, so each argument's kind reads as VELO_LT_ANY and the
     * callee decides: most consumers fall back to the runtime tag, while the
     * numeric-widening path (as_double_kind) treats ANY as unreachable (a math
     * builtin's argument is statically numeric). Read via @ref
     * velo_lang_native_arg_kind. */
    const velo_lang_type_kind_t *arg_kinds;
    /** The executor's keyed-ops record: how a STRUCT set
     * element's `__hash__`/`__eq__` runs inside add()/remove()/contains(),
     * passed EXPLICITLY (it replaced a thread-local hook). NULL when a caller
     * supplies none -- a struct-element op then faults cleanly; a scalar set
     * never reads it. */
    const struct velo_cgkeyed_ops *keyed;
    /** The executor's render-ops record: how `str(x)` runs
     * a struct's `__str__` through THE walker (velo/lang/render.h), passed
     * EXPLICITLY like @c keyed (it replaced the thread-local str() hook).
     * NULL when a caller supplies none -- a struct then renders opaquely. */
    const velo_lang_render_ops_t *render;
    velo_error_code_t error; /**< VELO_SUCCESS, or the failure the fn set. */
    char msg[VELO_LANG_EVAL_ERROR_MAX];
} velo_lang_native_ctx_t;

/** @brief The @p i-th argument's static type kind. Every call site bakes its
 * arguments' kinds (the VM refuses a site without them, and the compiler
 * requires recorded types), so @c arg_kinds is never NULL. */
static inline velo_lang_type_kind_t
velo_lang_native_arg_kind(const velo_lang_native_ctx_t *ctx, size_t i)
{
    assert(ctx->arg_kinds != NULL && "a native call without argument kinds");
    return ctx->arg_kinds[i];
}

/** @brief The @p i-th argument's bare PAYLOAD: the argument itself for a
 *  bare static kind, the cell's payload for a CELL kind -- whose VIEW is a
 *  borrowed pointer to its cell (velo_lang_view_cell,
 * DEC-72-S5-1), the tag dropped because the callee's own static reading fixes
 * what the payload means (a protocol's object, a set element's struct). A
 * caller that supplies no kinds passes bare values. */
static inline velo_lang_value_t
velo_lang_native_arg_payload(const velo_lang_native_ctx_t *ctx,
                             const velo_lang_value_t *args, size_t i)
{
    if (ctx->arg_kinds != NULL && velo_lang_slot_is_cell(ctx->arg_kinds[i])) {
        const velo_lang_cell_t *c = velo_lang_view_cell(args[i]);
        return c != NULL ? velo_lang_cell_payload(*c) : velo_lang_none();
    }
    return args[i];
}

/** @brief The @p i-th argument as a CELL: a cell kind's own cell (copied out
 *  of its view), a bare kind's value widened by its static kind -- for a
 *  callee that STORES it into a container whose slot may be a cell (an
 *  `append` onto a `List[Shape]`). */
static inline velo_lang_cell_t
velo_lang_native_arg_cell(const velo_lang_native_ctx_t *ctx,
                          const velo_lang_value_t *args, size_t i)
{
    assert(ctx->arg_kinds != NULL && "a cell argument needs its kind");
    if (ctx->arg_kinds == NULL) {
        return velo_lang_cell_none(); /* Release: no kind, no cell (the VM
                                         always supplies kinds) */
    }
    velo_lang_type_kind_t k = ctx->arg_kinds[i];
    if (velo_lang_slot_is_cell(k)) {
        const velo_lang_cell_t *c = velo_lang_view_cell(args[i]);
        return c != NULL ? *c : velo_lang_cell_none();
    }
    return velo_lang_cell_of(k, args[i]);
}

/** @brief The @p i-th argument as a KEY of a keyed container of static key
 *  kind @p kind (velo_lang_keyed_slot's operand): its payload, except at a
 *  by-value `T | None` key, where it is a view of the argument's cell (a
 *  bare argument widened by its kind), copied into @p tmp, the caller's
 *  storage, live for the keyed call. */
static inline velo_lang_value_t
velo_lang_native_arg_key(const velo_lang_native_ctx_t *ctx,
                         const velo_lang_value_t *args, size_t i,
                         velo_lang_type_kind_t kind, velo_lang_cell_t *tmp)
{
    if (kind != VELO_LT_OPTIONAL) {
        return velo_lang_native_arg_payload(ctx, args, i);
    }
    *tmp = velo_lang_native_arg_cell(ctx, args, i);
    return velo_lang_cell_view(tmp);
}

/** A native builtin: @p argc args (already arity-checked) -> @p *out. Returns
 * false and sets @c ctx->error / @c ctx->msg on a runtime fault. The
 * arguments are VALUE VIEWS by @c ctx->arg_kinds (a cell kind's is a borrowed
 * pointer to its cell, DEC-72-S5-1); the result is always BARE, of the row's
 * kind (a fallible row's ok half -- the VM builds the union). */
typedef bool (*velo_lang_native_fn)(velo_lang_native_ctx_t *ctx,
                                    const velo_lang_value_t *args, size_t argc,
                                    velo_lang_value_t *out);

/** One registry row.
 *
 * The last two fields are what make a native MODULE-SCOPED.
 * Every row that predates them leaves both NULL through C's aggregate rules,
 * which is the right default: a NULL @c module means a global builtin (`len`,
 * `abs`), and a NULL @c cname means the C backend has a bespoke emission arm
 * for it rather than a plain call. */
// static registry rows; field order mirrors the table columns
// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
typedef struct velo_lang_native {
    const char *name;
    uint8_t min_argc;
    uint8_t max_argc; /**< == min_argc for fixed arity. */
    velo_nat_arg_t arg_kind;
    velo_nat_ret_t ret_kind;
    velo_lang_native_fn fn;
    /** The stdlib module that must be imported to reach this native, or NULL
     *  for a global builtin. A module-scoped row is deliberately INVISIBLE to
     *  @ref velo_lang_native_find, so `popcount(x)` is not a bare builtin: it
     *  is reached only through a `@native` declaration inside that module,
     *  and the ordinary import-visibility rule then scopes it. */
    const char *module;
    /** The C function the code generator emits a direct call to. Both backends
     *  then run the SAME C code — the VM through @c fn, native through this —
     *  which is the only arrangement in which they cannot drift. */
    const char *cname;
    /** The header that DECLARES @c cname, which the generated C must include.
     *  Carried per row rather than assumed, because the emitted program is
     *  compiled by the USER's compiler with no velo build system to help it:
     *  a call with no declaration in scope is an implicit-int truncation of a
     *  64-bit result under default flags, not a clean error. */
    const char *cheader;
    /** Does this row PARK, and as which operation? @ref VELO_NAT_PARK_NONE for
     *  every synchronous row.
     *
     *  LAST IN THE STRUCT ON PURPOSE: the table is positionally initialized, so
     *  a field inserted anywhere earlier would silently shift `cheader` (and
     *  every other trailing member) in the ~40 rows that spell one. C's
     *  aggregate rules then leave this 0 -- @ref VELO_NAT_PARK_NONE -- for
     *  every row that does not mention it, which is the right default and needs
     *  no edit anywhere else. */
    velo_nat_park_t park;
    /** Does a call read only the current value of its arguments? False unless
     *  a row says so. True only for a bare builtin that never parks, reaches no
     *  other state and returns an immutable value (or a fallible one). Like
     *  a plain `xs[0]`, a repeated call sees its arguments as they are then,
     *  so `len` of a list or channel another step changed may differ. Read
     *  through @ref velo_lang_native_is_pure. Designated in the row, so the
     *  positional columns above stay put. */
    bool pure;
    /** The dunder a @ref pure row dispatches to on a struct argument, or NULL:
     *  user code, so the row is pure only where no struct or enum declares it.
     */
    const char *pure_unless_dunder;
    /** Bit i set: argument i is an `int` where @c arg_kind is @ref
     *  VELO_NAT_ARG_STRING (`s.find(sub, start)`, `s.ljust(width, fill)`) or
     *  @ref VELO_NAT_ARG_INT_THEN_STRING (`logging`'s configure rows).
     *  Designated in the row; the C backend's gate and emitter read the same
     *  bits through @ref velo_lang_native_arg_is_int. */
    uint8_t int_args;
    /** Bit i set: argument i also takes a `char` where @c arg_kind is @ref
     *  VELO_NAT_ARG_STRING (`s.center(width, '*')`), read through @ref
     *  velo_lang_native_arg_is_char. Designated in the row. */
    uint8_t char_args;
    /** The library alias the emitted C must link for @c cname (`"m"` for the
     *  `math` rows' libm calls), or NULL when the runtime archives define it.
     *  `velo --link-libs` prints it as `-l<lib>`, beside the `@extern` `lib=`
     *  aliases. Designated in the row. */
    const char *lib;
    /** A @ref VELO_NAT_PARK_OFFLOAD row's park-site lowering, and the
     *  `open` builtin's (velo_lang_open_call_t), NULL for every other row.
     *  Designated in the row. */
    const velo_lang_offload_ops_t *offload;
    /** The row's capability class, a set of the VELO_NAT_USES_* bits; zero
     *  is unclassified (refused by the gate). Designated in the row. */
    uint8_t uses;
    /** The row's part of the `touches` effect, a set of the
     *  VELO_NAT_TOUCHES_* bits; zero is unfilled (`dynamic`, refused by the
     *  gate). Designated in the row, so its position does not matter. */
    uint8_t touches;
    /** @ref VELO_NAT_ARG_DECLARED only: one letter per argument, the kind the
     *  C function takes at that position, which the declaration is held to:
     *  `i` int, `f` float, `b` bool, `s` str, `y` bytes, `U` a rank-1
     *  `Array[U8]`, `D` a rank-1 `Array[F64]`; a rank-3 Tensor of `U8`
     *  (`B`), `U16` (`W`) or `F32` (`F`). The row WRITES the positions of
     *  `G` (a rank-4 `Tensor[F32]`), `L` (a rank-1 `Array[I64]`), `P` and
     *  `R` (a rank-3 Tensor of `U8` and `U16`), which its declaration must
     *  take `mut`. Designated in the row. */
    const char *decl_args;
    /** @ref VELO_NAT_RET_DECLARED_ARRAY only: the letter (as in @c decl_args)
     *  of the Array the row mints, which the declaration's return is held
     *  to. Designated in the row. */
    char decl_ret;
    /** The row writes only within its Array arguments' existing bytes
     *  (never a growth: DEC-SP-6's word store), leaves in them no pointer
     *  to memory outside that Array that a later call reads before
     *  rewriting it, and keeps no pointer to an Array past the call:
     *  escape.c then lets a loop that passes it an outer Array rewind. Set
     *  only on a row audited to that contract (zlib's stream rows).
     *  Designated in the row. */
    bool array_in_place;
    /** The result is a machine address (`id`): it differs from run to run,
     *  so a macro's compile-time evaluation may not call the row (@ref
     *  velo_lang_native_compile_time_ok). Designated in the row. */
    bool address;
} velo_lang_native_t;

/** The HIDDEN builtin a struct invariant's mutation check calls when the
 *  predicate does not hold.
 *
 *  A REGISTRY ROW rather than a new statement kind, which is what keeps the
 *  backend delta at three enumerated places: the row (with its VM @c fn), the
 *  native gate's admission, and the code generator's bespoke emission arm. The
 *  checker splices an ordinary CALL of it, so every walker that already knows
 *  what a call is needs no arm at all.
 *
 *  UNFORGEABLE FROM SOURCE: the name carries @ref VELO_MANGLE_JOINT_INTERNAL,
 *  which embeds @ref VELO_MANGLE_SEP (`___`) — and the lexer rejects any
 *  identifier containing `___`. So no program can fault its way out of an
 *  invariant by calling this itself, and the row can live in the GLOBAL table
 *  (module NULL) without becoming surface.
 *
 *  It takes the invariant's type NAME as a str (so the VM's message can say
 *  whose invariant broke) and returns None. */
#define VELO_LANG_NATIVE_INVARIANT_FAULT                                       \
    "invariant" VELO_MANGLE_JOINT_INTERNAL "fault"

/** The HIDDEN identity builtin a derived graph traversal calls
 *  (`@derive[iter]`'s visited set): `id` itself, minus its @c address flag.
 *  Its result is only ever compared, never shown, so a macro's compile-time
 *  evaluation may run a traversal that `id` would refuse. Unforgeable from
 *  source as @ref VELO_LANG_NATIVE_INVARIANT_FAULT is: the name carries
 *  @ref VELO_MANGLE_JOINT_INTERNAL. */
#define VELO_LANG_NATIVE_IDENTITY "identity" VELO_MANGLE_JOINT_INTERNAL "id"

/** The deadline, in ms, of a raw-stream write called without `timeout=`
 *  (`sock_write`, `sock_write_bytes`): every write parks on writability, so
 *  a peer that stops reading holds a task for at most this long, never a
 *  scheduler thread. `timeout=0` polls (the write does what it can now and
 *  never parks) and `timeout=None` arms no deadline (io_timeout.h). Equal to
 *  `http.default_write_timeout_ms`. */
#define VELO_LANG_SOCK_WRITE_DEFAULT_TIMEOUT_MS 30000

/** The deadline, in ms, of a `connect` called without `timeout=`: a peer that
 *  never answers the SYN fails the connect here rather than after the
 *  kernel's own retries (about 130 s on Linux; docs/dos-census.md row S6).
 *  `timeout=None` waits with no deadline. */
#define VELO_LANG_CONNECT_DEFAULT_TIMEOUT_MS 30000

/** The module of the `to_le_bytes` / `from_le_bytes` rows: it carries the
 *  internal joint, so no `import` names it and only the compiler, which
 *  finds the rows by @ref velo_lang_native_find_in_module, reaches them. */
#define VELO_NATIVE_ARRAY_MODULE "array" VELO_MANGLE_JOINT_INTERNAL "conv"

/** @brief Index of the GLOBAL native named @p name (@p len bytes), or -1.
 *  Module-scoped rows are never returned (see @c velo_lang_native_t::module).
 */
int velo_lang_native_find(const char *name, size_t len);

/** @brief Index of the native @p name (@p len bytes) declared by @p module
 *  (NUL-terminated), or -1. This is what a `@native` declaration resolves
 *  through; the declaration's own visibility is the ordinary module-import
 *  rule, so this lookup needs no scope of its own. */
int velo_lang_native_find_in_module(const char *module, const char *name,
                                    size_t len);

/** @brief The registry row at @p index (valid 0..count-1). */
const velo_lang_native_t *velo_lang_native_at(int index);

/** Is the bare builtin @p name pure? (see velo_lang_native_t.pure) @p dunder,
 *  if the answer is true, receives the row's @c pure_unless_dunder, which the
 *  caller owes a check against the program's structs. Reader: the macro
 *  expander's evaluate-once rule (typecheck_macro.c macro_call_is_pure). */
bool velo_lang_native_is_pure(const char *name, size_t len,
                              const char **dunder);

/** May a macro's compile-time evaluation call @p row? Only when it reaches
 *  nothing outside the program (@c uses is @ref VELO_NAT_USES_NONE) and
 *  computes from its arguments alone (@c touches is @ref
 *  VELO_NAT_TOUCHES_NONE): no file, socket, process, clock, entropy, stdio
 *  or process state; nor may it call a row whose result is an @c address,
 *  which would put a run's heap layout into the program. A dunder such a row
 *  dispatches to runs on a sub-VM that refuses the same. Reader: the VM's
 *  CALL_NATIVE (vm_ops_call.inc). */
bool velo_lang_native_compile_time_ok(const velo_lang_native_t *row);

/** Is argument @p index of the bare builtin @p name an `int` among str
 *  arguments (see velo_lang_native_t.int_args)? False for an unknown name. */
bool velo_lang_native_arg_is_int(const char *name, size_t len, size_t index);

/** The registry names of the list scans (a str's `index`/`count` and a set's
 *  `remove` keep theirs): the reserved joint keeps a user name from ever
 *  spelling them. */
#define VELO_NAT_LIST_INDEX "list" VELO_MANGLE_SEP "index"
#define VELO_NAT_LIST_COUNT "list" VELO_MANGLE_SEP "count"
#define VELO_NAT_LIST_REMOVE "list" VELO_MANGLE_SEP "remove"

/** The callee names of the list operators' rewritten calls (`xs + ys`,
 *  `xs * n`, `n * xs`, `xs *= n`): reserved spellings no user code can write.
 *  The first three are dedicated opcodes (a new list is minted in the run's
 *  pools); the in-place repeat is a registry native. */
#define VELO_NAT_LIST_CONCAT "list" VELO_MANGLE_SEP "concat"
#define VELO_NAT_LIST_REPEAT "list" VELO_MANGLE_SEP "repeat"
#define VELO_NAT_LIST_REPEAT_LEFT "list" VELO_MANGLE_SEP "repeat_left"
#define VELO_NAT_LIST_REPEAT_IN "list" VELO_MANGLE_SEP "repeat_in"

/** The callee names of a served Dict's rewritten ops (velo/lang/ast.h's
 *  VELO_AST_CALL_BUILTIN_SERVED_*): reserved spellings no user code can
 *  write, the handle at items[0]. */
#define VELO_NAT_SERVED_GET "served" VELO_MANGLE_SEP "get"
#define VELO_NAT_SERVED_GET_OR "served" VELO_MANGLE_SEP "get_or"
#define VELO_NAT_SERVED_HAS "served" VELO_MANGLE_SEP "has"
#define VELO_NAT_SERVED_LEN "served" VELO_MANGLE_SEP "len"
#define VELO_NAT_SERVED_SET "served" VELO_MANGLE_SEP "set"
#define VELO_NAT_SERVED_DEL "served" VELO_MANGLE_SEP "del"
#define VELO_NAT_SERVED_UPDATE "served" VELO_MANGLE_SEP "update"

/** Does argument @p index of the bare builtin @p name also take a `char` (see
 *  velo_lang_native_t.char_args)? False for an unknown name. */
bool velo_lang_native_arg_is_char(const char *name, size_t len, size_t index);

struct velo_lang_list;
struct velo_lang_list_pool;

/** @brief Split @p len bytes at @p base into a list of line strings (dropping
 *  the trailing empty after a final '\n'), minted in @p lp / @p sp. NULL on
 * OOM. Shared by both backends so `lines()` agrees. */
struct velo_lang_list *velo_lang_build_lines(struct velo_lang_list_pool *lp,
                                             velo_lang_string_pool_t *sp,
                                             const char *base, size_t len);

/** @brief Decode @p len UTF-8 bytes at @p base into a List[char] of code points
 *  (int-represented), minted in @p lp. The VM's `s.chars()` — no string pool, a
 *  char is an int. Returns NULL on failure: @p *bad_utf8 is set true for a
 *  malformed sequence (the caller faults) and false for OOM. Shared so the VM
 *  and the codegen `velo_cg_chars` decode identically. */
struct velo_lang_list *velo_lang_build_chars(struct velo_lang_list_pool *lp,
                                             const char *base, size_t len,
                                             bool *bad_utf8);

/** @brief Split @p len bytes at @p base on every non-overlapping occurrence of
 *  @p sep (@p sep_len bytes), minted in @p lp / @p sp -- Python semantics:
 *  consecutive/leading/trailing separators yield empty elements,
 *  `"".split(",")` is `[""]`. At most @p limit separators are taken (a
 *  negative limit takes them all) and, for @p rev, the separators are found
 *  from the RIGHT (`s.rsplit(sep, limit)`); the pieces stay in string order.
 *  @p sep_len == 0 sets @p *bad_sep and returns NULL (the caller faults, a
 *  bad-argument-value posture like `sock_read`'s bad `max`, never a checked
 *  `!` union). NULL with @p *bad_sep left false means OOM. Shared so the VM
 *  and the codegen `velo_cg_split` / `velo_cg_split_n` agree. */
struct velo_lang_list *velo_lang_build_split_n(struct velo_lang_list_pool *lp,
                                               velo_lang_string_pool_t *sp,
                                               const char *base, size_t len,
                                               const char *sep, size_t sep_len,
                                               int64_t limit, bool rev,
                                               bool *bad_sep);

/** @brief Split @p len bytes at @p base into lines on \n, \r\n and a lone \r,
 *  minted in @p lp / @p sp — no trailing empty element after a final
 *  newline (Python semantics). Never fails except OOM (NULL). Shared so the
 *  VM and the codegen `velo_cg_splitlines` agree. */
struct velo_lang_list *
velo_lang_build_splitlines(struct velo_lang_list_pool *lp,
                           velo_lang_string_pool_t *sp, const char *base,
                           size_t len);

/** @brief Build a list of a dict's keys / values in insertion order (a shallow
 *  value copy of each entry), minted in @p lp. The VM's `d.keys()`/`d.values()`
 *  — the result list is not a native RET kind, so a dedicated builder. NULL on
 *  OOM. */
struct velo_lang_dict; /* out-of-line: only the key/value columns are walked */
struct velo_lang_list *
velo_lang_build_dict_keys(struct velo_lang_list_pool *lp,
                          const struct velo_lang_dict *d);
struct velo_lang_list *
velo_lang_build_dict_values(struct velo_lang_list_pool *lp,
                            const struct velo_lang_dict *d);

/** @brief Render a print line (the `print` builtin's body: @p n values,
 * separated by @p sep, ended by @p end, each rendered by its static type's
 * descriptor from @p descs -- required, every entry too: a print argument's
 * type is always recorded, never the runtime tag)
 * into a freshly heap-allocated buffer, through THE walker
 * (velo/lang/render.h's velo_lang_render_slots): each value becomes its
 * slot by its static kind and @p ops is the executor's record
 * (a struct's `__str__`, an enum's string form, the VM's container bodies;
 * nullable: every struct then renders opaquely). The VM stages EVERY print
 * through it (a faulting `__str__` then writes nothing) and
 * writes the bytes to the task's stdout slot (@ref velo_lang_print_put)
 * or, for `file=`, to the File. On success sets @p *out_buf
 * + @p *out_len and returns true; false on OOM (the caller frees the line
 * with velo_memory_budget_free, velo/memory_budget.h). @p sep goes between the
 * values and @p end after the last (`print`'s `sep=` / `end=`); NULL is the
 * default (" " and "\n"), an empty string is used as given. */
bool velo_lang_render_line(char **out_buf, size_t *out_len,
                           const velo_lang_render_ops_t *ops,
                           const velo_lang_value_t *a,
                           const velo_lang_render_desc_t *const *descs,
                           size_t n, const velo_cgstr *sep,
                           const velo_cgstr *end);

/** @brief The VM's `body_of` render op (velo_lang_render_ops_t): the element
 * columns of the VM's list/tuple/dict/set/range object in @p slot -- the
 * body that follows the wrapper's owner word (list.h, dict.h, set.h,
 * range.h). @p ctx and @p d are unread. */
void velo_lang_render_body_of(void *ctx, const velo_lang_render_desc_t *d,
                              int64_t slot, velo_lang_render_body_t *out);

#endif /* VELO_LANG_NATIVE_H */
