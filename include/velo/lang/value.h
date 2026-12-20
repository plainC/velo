/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file value.h
 * @brief domain.velo runtime values: the bare value view and the cell.
 *
 * Two types (docs/vm-debox-design.md §R8): the BARE value view
 * (velo_lang_value_t), the 8-byte payload whose meaning a static kind fixes,
 * and the CELL (velo_lang_cell_t), the {tag, payload} pair of a value whose
 * static kind does not fix its runtime shape. Passive data + inline
 * constructors only.
 */
#ifndef VELO_LANG_VALUE_H
#define VELO_LANG_VALUE_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/int_ops.h" /* velo_lang_ifloordiv / imod / ipow */
#include "velo/macros.h"       /* VELO_STATIC_ASSERT_GLOBAL */
#include "velo/types.h"        /* velo_error_code_t (diag) */

/** Runtime value kind. The `debug` module's `ValueKind` repeats these values
 * in this order. */
typedef enum velo_lang_value_kind {
    VELO_LANG_NONE = 0, /**< The None value. */
    VELO_LANG_INT,      /**< 64-bit signed integer. */
    VELO_LANG_FLOAT,    /**< Double-precision float. */
    VELO_LANG_BOOL,     /**< Boolean. */
    VELO_LANG_LIST,     /**< List (pool-owned heap object). */
    VELO_LANG_FUTURE,   /**< Future (pool-owned awaitable cell). */
    VELO_LANG_STRUCT,   /**< Struct instance (pool-owned heap object). */
    VELO_LANG_STRING,   /**< String (pool-owned immutable heap object). */
    VELO_LANG_DICT, /**< Dict (pool-owned heap object; hashable-scalar keys). */
    VELO_LANG_SET,  /**< Set (pool-owned heap object; hashable elems). */
    VELO_LANG_CHAN, /**< Channel (pool-owned; a task-to-task value conduit). */
    VELO_LANG_RANGE, /**< Range (pool-owned; a lazy integer sequence). */
    VELO_LANG_FILE,  /**< File (pool-owned; a cooperative read/write handle). */
    VELO_LANG_SOCKET, /**< Socket (pool-owned; an AF_UNIX stream handle). */
    VELO_LANG_FUNC,   /**< Function value (a record pointer: a lambda/task +
                         captures, closure.h). */
    VELO_LANG_EXTERN, /**< An opaque `@extern` handle: a bare foreign C
                        pointer, UNMANAGED (the C library owns its lifetime —
                        velo never frees or copies it). The sanctioned
                        `void *`-style static escape hatch: statically typed as
                        its named extern struct, its runtime shape is just a
                        pointer. */
    VELO_LANG_ARRAY,  /**< `Array[T]` raw storage block (pool-owned). THE
                         UNBOXED one: its elements are raw dtype-format bytes,
                         never velo_lang_value_t — see array.h. */
    VELO_LANG_GEN     /**< A live GENERATOR instance (a record whose frame its
                         consumer pushes per pull, ;
                         defined in vm.c, owned by the minting vm_state's gens
                         pool). INTERNAL ONLY: the type system never names it — it
                         exists solely between VELO_OP_GEN_MAKE and the consuming
                         loop's NEXT/FREE, and is not a user value (no Gen[T]
                         surface yet — see the lazy-generators plan). */
} velo_lang_value_kind_t;

/* Opaque list object; defined in list.h/list.c and owned by a per-run pool
 * (used by the bytecode VM), so a VELO_LANG_LIST value
 * only borrows the pointer. */
struct velo_lang_list;
/* Runtime future cell (velo/future.h). A VELO_LANG_FUTURE value borrows the
 * pointer; the run's future pool holds the reference (see future_pool.h), so —
 * like lists — values copy freely without per-value reference counting. */
struct velo_future;
/* Struct instance; defined in struct.h/struct.c and owned by a per-run pool, so
 * a VELO_LANG_STRUCT value only borrows the pointer (like lists). Mutable
 * within a task; does not cross a task boundary in this phase. */
struct velo_lang_struct;
/* Immutable string; defined in string.h/string.c and owned by a per-run pool,
 * so a VELO_LANG_STRING value only borrows the pointer (like lists). */
struct velo_lang_string;
/* Dict object; defined in dict.h/dict.c and owned by a per-run pool, so a
 * VELO_LANG_DICT value only borrows the pointer (like lists). Mutable within a
 * task; does not cross a task boundary in this phase. */
struct velo_lang_dict;
/* Set object; defined in set.h/set.c and owned by a per-run pool, so a
 * VELO_LANG_SET value only borrows the pointer (like lists). Mutable within a
 * task; does not cross a task boundary in this phase. */
struct velo_lang_set;
/* Channel object; defined in chan.h/chan.c and owned by the minting task's
 * pool, so a VELO_LANG_CHAN value only borrows the pointer (like a future).
 * UNLIKE the mutable compounds, a channel MAY cross a task boundary (that is
 * its purpose): a spawned child borrows the same cell to send/recv against. */
struct velo_chan;
/* Range object; defined in range.h/range.c and owned by a per-run pool, so a
 * VELO_LANG_RANGE value only borrows the pointer (like lists). Immutable: a
 * lazy integer sequence (start/stop/step) that iterates without materialising a
 * list, so `for i in range(huge)` never allocates per element. */
struct velo_lang_range;
/* File handle; defined in file.h/file.c and owned by a per-run pool, so a
 * VELO_LANG_FILE value only borrows the pointer (like lists). Task-owned: a
 * File does NOT cross a task boundary (its fd + read cursor are single-owner).
 */
struct velo_lang_file;
/* Socket handle; defined in socket.h/socket.c and owned by a per-run pool, so a
 * VELO_LANG_SOCKET value only borrows the pointer (like Files). Task-owned: a
 * Socket does NOT cross a task boundary. */
struct velo_lang_socket;
/* Function value (closure); defined in closure.h/closure.c: a record minted
 * in the run's struct arena (or a capture-less value's static record owned
 * by the program), so a VELO_LANG_FUNC value only borrows
 * the pointer (like structs). Task-owned: it does NOT cross a task
 * boundary (a spawn argument SHAREs it; the FUNC crossing row is S4). */
struct velo_lang_closure;
/* Raw storage block; defined in array.h/array.c and owned by a per-run pool,
 * so a VELO_LANG_ARRAY value only borrows the pointer (like lists). Mutable
 * within a task; does NOT cross a task boundary (the checker's array_fence
 * refuses every position from which one could). */
struct velo_lang_array;
/* Live generator instance; defined in vm.c (a record: its suspended frame)
 * and owned by the minting vm_state's gens pool. A
 * VELO_LANG_GEN value only borrows the pointer; it never leaves the
 * consuming loop's operand-stack span. */
struct velo_lang_gen;
/* Common leading prefix of every heap compound above (object.h): its minting
 * pool at offset 0. The `obj` union member below reads any compound's owner
 * without knowing its concrete type. */
struct velo_lang_obj_header;

/** The payload of a value: one 8-byte word whose meaning a STATIC kind fixes
 *  (an opcode's, a container's stamp, a layout's kinds[], a row's). Shared by
 *  the bare view (@ref velo_lang_value_t) and the cell (@ref velo_lang_cell_t),
 *  so both read the same members (`v.as.i`, `c.as.strct`). */
typedef union velo_lang_payload {
    int64_t i;                         /**< an int / enum / char. */
    double f;                          /**< a float. */
    bool b;                            /**< a bool. */
    struct velo_lang_list *list;       /**< a list / tuple (borrowed). */
    struct velo_future *future;        /**< a future (borrowed). */
    struct velo_lang_struct *strct;    /**< a struct, NULL = None (borrowed). */
    struct velo_lang_string *str;      /**< a str / bytes (borrowed). */
    struct velo_lang_dict *dict;       /**< a dict (borrowed). */
    struct velo_lang_set *set;         /**< a set (borrowed). */
    struct velo_chan *chan;            /**< a channel (borrowed). */
    struct velo_lang_range *range;     /**< a range (borrowed). */
    struct velo_lang_file *file;       /**< a File (borrowed). */
    struct velo_lang_socket *sock;     /**< a Socket (borrowed). */
    struct velo_lang_closure *closure; /**< a function value (borrowed). */
    void *handle; /**< an `@extern` handle: a bare foreign C pointer. */
    struct velo_lang_array *array; /**< an Array (borrowed). */
    struct velo_lang_gen *gen;     /**< a generator (borrowed; vm.c-owned). */
    /** Any compound as its common prefix (object.h) -- reads @c owner (and,
     * later, any shared header field) without knowing the concrete type. */
    struct velo_lang_obj_header *obj;
} velo_lang_payload_t;

/**
 * @brief A BARE value view (docs/vm-debox-design.md §R8): the
 *        payload and nothing else.
 *
 * It carries NO runtime tag: what its word means is the static kind its
 * holder supplies beside it (the slot codec's rule, slot.h). A value whose
 * static kind does not fix its runtime shape -- a sum, a protocol, an error
 * union, ANY -- is a @ref velo_lang_cell_t, never this.
 */
typedef struct velo_lang_value {
    velo_lang_payload_t as;
} velo_lang_value_t;

/**
 * @brief A CELL: the {tag, payload} pair of a value whose static kind is a
 *        CELL kind (velo_lang_slot_is_cell: a sum, a protocol, an error
 *        union, ANY, VAR, the VM's GEN), whose runtime tag is real data.
 *
 * native's velo_cgproto shape (the tag word at offset 0, the object word at
 * offset 8, asserted below and in vm.c beside cgstruct.h's reader). THE ONLY
 * tagged type the VM has: the inline pair on the operand
 * stack and in a struct body, the cell a container mints for a cell-stamped
 * slot. Its tag is read through velo_lang_cell_tag_read alone.
 */
typedef struct velo_lang_cell {
    velo_lang_value_kind_t tag; /**< the runtime kind of @c as. */
    velo_lang_payload_t as;     /**< the payload, read by @c tag. */
} velo_lang_cell_t;

/* DEC-72-7 (docs/vm-debox-design.md): pin the representation so
 * an accidental size regression is a compile error. S5 dropped the bare
 * value's tag: a value view is the 8-byte payload; the cell is the 16-byte
 * {tag, payload} pair on every platform this project targets (LP64 and
 * LLP64 both put the widest union member -- a pointer -- at 8 bytes). */
VELO_STATIC_ASSERT_GLOBAL(sizeof(velo_lang_value_t) == 8,
                          velo_lang_value_t_slot_size_changed);
VELO_STATIC_ASSERT_GLOBAL(sizeof(velo_lang_cell_t) == 16,
                          velo_lang_cell_t_size_changed);

/**
 * @brief THE single sanctioned way to read a CELL's runtime tag .
 *
 * After S5 the bare value view has no tag at all (the compiler proves no
 * reader of a uniform tag exists); the cell's tag is real data, read only
 * where a static cell kind says the value IS a cell. Every read is marked by
 * this accessor so `tools/check_value_tag_reads.sh` (the ctest gate
 * `value_tag_reads`) can count and pin them.
 */
static inline velo_lang_value_kind_t
velo_lang_cell_tag_read(velo_lang_cell_t c)
{
    return c.tag;
}
#define VELO_LANG_CELL_TAG_READ(c) velo_lang_cell_tag_read(c)

/** The cell {@p tag, @p v's payload}: a cell whose tag the caller KNOWS (an
 *  error value it built, a handle it was handed). velo_lang_cell_of (slot.h)
 *  is the widening of a bare value by its static kind. */
static inline velo_lang_cell_t
velo_lang_cell_make(velo_lang_value_kind_t tag, velo_lang_value_t v)
{
    return (velo_lang_cell_t){.tag = tag, .as = v.as};
}

/** The None cell (the all-zero pair: VELO_LANG_NONE is 0). */
static inline velo_lang_cell_t
velo_lang_cell_none(void)
{
    return (velo_lang_cell_t){.tag = VELO_LANG_NONE, .as = {.i = 0}};
}

/** @p c's payload as a bare view: the NARROW of a cell whose tag the caller
 *  has already decided (a matched variant, an `!`-unwrapped ok value). */
static inline velo_lang_value_t
velo_lang_cell_payload(velo_lang_cell_t c)
{
    return (velo_lang_value_t){.as = c.as};
}

/** The VIEW of the cell at @p c: a CELL kind's
 *  value view is a pointer to the cell that holds it -- the meaning a cell
 *  kind's 8-byte container slot has (slot.h) -- carried in the payload's
 *  pointer word (velo_lang_view_cell reads it back). BORROWED: valid while
 *  the cell's storage is not written; a holder that keeps the value copies
 *  the cell. */
static inline velo_lang_value_t
velo_lang_cell_view(const velo_lang_cell_t *c)
{
    return (velo_lang_value_t){.as = {.handle = (void *)(uintptr_t)c}};
}

/** The cell a CELL kind's value view @p v points at (velo_lang_cell_view),
 *  or NULL. Only for a view whose static kind is a cell kind. */
static inline const velo_lang_cell_t *
velo_lang_view_cell(velo_lang_value_t v)
{
    return (const velo_lang_cell_t *)v.as.handle;
}

static inline velo_lang_value_t
velo_lang_none(void)
{
    return (velo_lang_value_t){.as = {.i = 0}};
}

static inline velo_lang_value_t
velo_lang_int(int64_t v)
{
    return (velo_lang_value_t){.as = {.i = v}};
}

static inline velo_lang_value_t
velo_lang_float(double v)
{
    return (velo_lang_value_t){.as = {.f = v}};
}

static inline velo_lang_value_t
velo_lang_bool(bool v)
{
    return (velo_lang_value_t){.as = {.b = v}};
}

static inline velo_lang_value_t
velo_lang_list_value(struct velo_lang_list *l)
{
    return (velo_lang_value_t){.as = {.list = l}};
}

static inline velo_lang_value_t
velo_lang_array_value(struct velo_lang_array *a)
{
    return (velo_lang_value_t){.as = {.array = a}};
}

static inline velo_lang_value_t
velo_lang_future_value(struct velo_future *f)
{
    return (velo_lang_value_t){.as = {.future = f}};
}

static inline velo_lang_value_t
velo_lang_struct_value(struct velo_lang_struct *s)
{
    return (velo_lang_value_t){.as = {.strct = s}};
}

static inline velo_lang_value_t
velo_lang_string_value(struct velo_lang_string *s)
{
    return (velo_lang_value_t){.as = {.str = s}};
}

static inline velo_lang_value_t
velo_lang_dict_value(struct velo_lang_dict *d)
{
    return (velo_lang_value_t){.as = {.dict = d}};
}

static inline velo_lang_value_t
velo_lang_set_value(struct velo_lang_set *s)
{
    return (velo_lang_value_t){.as = {.set = s}};
}

static inline velo_lang_value_t
velo_lang_chan_value(struct velo_chan *c)
{
    return (velo_lang_value_t){.as = {.chan = c}};
}

static inline velo_lang_value_t
velo_lang_range_value(struct velo_lang_range *r)
{
    return (velo_lang_value_t){.as = {.range = r}};
}

static inline velo_lang_value_t
velo_lang_file_value(struct velo_lang_file *f)
{
    return (velo_lang_value_t){.as = {.file = f}};
}

static inline velo_lang_value_t
velo_lang_socket_value(struct velo_lang_socket *s)
{
    return (velo_lang_value_t){.as = {.sock = s}};
}

static inline velo_lang_value_t
velo_lang_closure_value(struct velo_lang_closure *c)
{
    return (velo_lang_value_t){.as = {.closure = c}};
}

static inline velo_lang_value_t
velo_lang_extern_value(void *h)
{
    return (velo_lang_value_t){.as = {.handle = h}};
}

/* The integer semantics of `//`, `%`, and `**` (velo_lang_ifloordiv / imod /
 * ipow) live in velo/lang/int_ops.h, shared with the C backend's codegen
 * runtime (cgrt.h) so both backends agree exactly. Callers guard b != 0 and
 * exp >= 0. */

/* ------------------------------------------------------------------------- *
 * Shared lang diagnostics + limits (used by the VM and the C backend).
 * ------------------------------------------------------------------------- */

/** Size of the lang diagnostic message buffer -- THE one fault-message
 *  capacity: the C backend's buffer (cgrt.h's VELO_CG_FAULT_MSG_MAX) is
 *  defined as it, and tools/faultmsg_census.sh reads its row limit from this
 *  line. */
#define VELO_LANG_EVAL_ERROR_MAX 160

/** Maximum arguments to any call. Shared so a variadic native's arity cap
 * matches across the backends. Capped at VELO_AST_BIND_MAX (the call-binding
 * result buffers); the call opcodes' argc field is 8 bits, so the encoding
 * permits far more. */
#define VELO_LANG_MAX_ARGS 32

/**
 * @struct velo_lang_eval_diag_t
 * @brief Where evaluation/compilation failed. Populated only on a non-success
 *        return. (The shared lang diagnostic for the VM and the C
 *        backend.)
 */
typedef struct velo_lang_eval_diag {
    velo_error_code_t error; /**< VELO_SUCCESS or the failure code. */
    uint32_t line;           /**< 1-based source line of the fault. */
    uint32_t col;            /**< 1-based source column of the fault. */
    /**
     * The file @c line / @c col are in. Needed for the reason
     * @ref velo_lang_diag_t's own @c path field is: a merged program has one
     * AST and several sources, so a runtime fault inside an imported module
     * must name THAT module's file.
     *
     * UNLIKE the compile-time twin, the ENTRY file is named here too, not left
     * NULL for the reporter to fill: the C backend bakes every module's path
     * into the emitted unit and has no reporter to ask, and the two backends
     * must name the same file for the same fault. NULL therefore means the
     * program carries no module-path table at all — it was parsed rather than
     * loaded — and the reporter falls back to the path it was given.
     *
     * BORROWED from the PROGRAM node's @c mod_paths, which the loader owns and
     * which outlives the run by contract (@ref velo_lang_loaded_t). A caller
     * that keeps the diagnostic past @ref velo_lang_loaded_free must copy it.
     */
    const char *path;
    char msg[VELO_LANG_EVAL_ERROR_MAX]; /**< Human-readable detail. */
} velo_lang_eval_diag_t;

#endif /* VELO_LANG_VALUE_H */
