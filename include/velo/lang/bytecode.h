/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file bytecode.h
 * @brief domain.velo bytecode: the compiled form executed by the stackless VM.
 *
 * The compiler (compiler.c) lowers a task body to a @ref velo_chunk_t — a flat
 * instruction array plus a constant pool — and the VM (vm.c) executes it on an
 * explicit operand stack + locals, so all execution state is heap-resident and
 * the VM can suspend (sleep / Domain-join) by saving its program counter and
 * stacks. See docs/lang/README.md (Backend).
 *
 * VM-1 was straight-line scalar arithmetic; VM-2 adds control flow (jumps, used
 * to lower `for … in`) and list values (build / index / len); VM-3 adds
 * user-task calls (@ref VELO_OP_CALL over a compiled program's function table,
 * run on an explicit call-frame stack); VM-4 adds suspension (@ref
 * VELO_OP_SLEEP parks the VM-task on a timer and resumes — from anywhere in the
 * call stack, since all execution state is heap-resident); VM-5 adds structured
 * concurrency (@ref VELO_OP_DOMAIN_OPEN / @ref VELO_OP_SPAWN / @ref
 * VELO_OP_DOMAIN_JOIN lower `with Domain()` + `spawn` onto a nursery). A fused
 * @ref VELO_OP_FOR_ITER drives `for … in` (one dispatch per iteration over a
 * stack-resident (list, index) iterator) instead of a hand-rolled
 * compare/index/increment opcode sequence.
 */
#ifndef VELO_LANG_BYTECODE_H
#define VELO_LANG_BYTECODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h"     /* velo_arena_t (the render descriptors) */
#include "velo/lang/fuse.h" /* velo_fuse_recipe_t — the chunk's fused-chain pool */
#include "velo/lang/type.h" /* velo_lang_type_kind_t (baked return type) */
#include "velo/lang/value.h"

struct velo_ast_node; /* borrowed struct-decl type tags (see velo_chunk_t). */
struct velo_lang_struct_layout; /* velo/lang/struct.h: a ctor site's stamp */

/**
 * @struct velo_pos_entry_t
 * @brief One row of a chunk's SOURCE-POSITION side table: "from instruction
 *        @c at onwards, the source is @c path:@c line:@c col".
 *
 * The bytecode itself is unchanged — @ref velo_instr_t stays two fields — so
 * this costs nothing on the happy path and is consulted only when a runtime
 * fault has to say WHERE it happened (T2b).
 *
 * A row is appended only when the position CHANGES, and the compiler sets the
 * position once per STATEMENT, so the table is one row per statement that
 * emitted code rather than one per instruction.
 *
 * @c path is BORROWED from the PROGRAM node's @c mod_paths (the loader owns it
 * and outlives the run, exactly as a checker diagnostic's module path does).
 * EVERY module is named, the entry file included — see
 * @ref velo_lang_eval_diag_t's @c path for why this differs from the
 * compile-time convention. NULL means the program carries no path table at
 * all: it was parsed rather than loaded.
 */
typedef struct velo_pos_entry {
    uint32_t at;      /**< First instruction index this position covers. */
    uint32_t line;    /**< 1-based source line. */
    uint32_t col;     /**< 1-based source column. */
    const char *path; /**< Borrowed module path, or NULL for the main file. */
} velo_pos_entry_t;

/**
 * @struct velo_lang_spawn_site_t
 * @brief Where a spawned child came from: the SPAWN instruction @c at, the
 *        callee's task name and the line of the spawn.
 *
 * One row per SPAWN op, ascending by @c at. A child's failed future carries a
 * POINTER to its row (vm.c's child detail), so a row lives as long as the
 * chunk (program lifetime); @c task is a borrowed slice of the program's
 * source, as @ref velo_lang_function_t's name is.
 */
typedef struct velo_lang_spawn_site {
    uint32_t at;      /**< The SPAWN instruction's index. */
    uint32_t line;    /**< The spawn's line (its position row); 0 = none. */
    const char *task; /**< The callee's name (not NUL-terminated). */
    uint32_t task_len;
    /** Bit i: parameter i is BORROWED, not moved (an argument the checker
     *  stamped `spawn_borrow`, DEC-1573-1 (b)): the SPAWN leaves its Socket
     *  in the spawner's pool. A task has at most 32 parameters
     *  (VELO_LANG_MAX_ARGS). */
    uint32_t borrow_mask;
} velo_lang_spawn_site_t;

/**
 * @brief A VM SLOT KIND (docs/vm-debox-design.md §R7,
 *        DEC-72-S4-3): what an operand-stack, local or constant slot holds,
 *        statically. A @ref velo_lang_type_kind_t -- the slot codec's stamp
 *        (velo/lang/slot.h) -- or one of the two VM-only codes below, which
 *        no @ref velo_lang_type_t names. A byte, because every kind fits one
 *        (VELO_LT_KIND_COUNT + 2 < 256, asserted).
 */
typedef uint8_t velo_vm_kind_t;

/** A live GENERATOR instance (VELO_LANG_GEN): internal to the consuming
 *  loop, but a copy rides a compiler temporary, so a local
 *  row names it. A bare pointer slot. */
#define VELO_VM_KIND_GEN ((velo_vm_kind_t)VELO_LT_KIND_COUNT)
/** The JOIN of two different bare classes at a merge point (the kind walker's
 *  lattice, vm_kinds.c): only a CELL consumer may read such a slot; a bare
 *  read of it is a finding. Never written by the compiler. */
#define VELO_VM_KIND_MIXED ((velo_vm_kind_t)(VELO_LT_KIND_COUNT + 1))
/** The HIGH half of a two-slot CELL (DEC-72-R2 (b)): the
 *  second slot of a cell-kinded value on the operand stack (the walker's
 *  map) or in a local row (the row's HI twin). Never a value's own kind. */
#define VELO_VM_KIND_HI ((velo_vm_kind_t)(VELO_LT_KIND_COUNT + 2))
/** The shadow-kind lane's STAMP for a cell's low slot (DEC-72-S4-9): an arm
 * that pushes a {tag, obj} pair stamps CELL, HI; the map's own byte there is
 * the walker's precise cell kind. */
#define VELO_VM_KIND_CELL ((velo_vm_kind_t)(VELO_LT_KIND_COUNT + 3))
_Static_assert(VELO_LT_KIND_COUNT + 4 < 256,
               "a velo_vm_kind_t no longer fits a byte");

/**
 * @struct velo_rkind_entry_t
 * @brief One row of a chunk's RESULT-KIND side table (DEC-72-S4-2):
 * "the instruction at @c at pushes a value of slot kind
 *        @c kind". Recorded ONLY for the instructions whose pushed kind the
 *        opcode itself does not fix -- an INDEX's element, a FOR_ITER's
 *        element, a CALL_METHOD's / CALL_VALUE's / CALL_NATIVE's /
 *        EXTERN_CALL's result, an AWAIT's, a SELECT_TRY's binding, the
 *        fallible socket / TLS results, FOR_VAL, DICT_GET, LIST_POP and the
 *        tensor element reads -- so the table is sparse. Rows ascend by
 *        @c at (appended in emission order), so @ref velo_chunk_rkind
 *        binary-searches them. Read by the Debug kind walker (vm_kinds.c);
 *        the dispatch loop never reads it.
 */
typedef struct velo_rkind_entry {
    uint32_t at;         /**< The instruction index. */
    velo_vm_kind_t kind; /**< The slot kind it pushes. */
    int32_t view;        /**< A SELECT_TRY's fault view (`case r = await h !
                              TaskFault:`): 1 + the sdecls index of the fault
                              value's decl; else 0. */
} velo_rkind_entry_t;

/**
 * @struct velo_cancel_head_t
 * @brief One row of a chunk's CANCEL-HEAD table (design
 *        docs/defer-on-cancel-design.md §4.5): where a task cancelled while
 *        suspended at @c resume_pc starts running its cancel-time defers.
 *
 * Keyed on the RESUME pc a park saves in its frame — the park opcode's own
 * index for the ops that re-run on resume, the NEXT index for SLEEP /
 * COOP_TICK / SELECT_WAIT and (S4) a CALL / CALL_VALUE / CALL_METHOD (the
 * caller frame of a sync call, suspended past it while its callee frames
 * run), which resume past themselves — so the driver needs
 * no per-opcode normalisation. Rows ascend by @c resume_pc and are unique
 * (two adjacent parks that would share a key share a chain by construction:
 * nothing armed between them emitted any code). @c landing_pc is the first
 * instruction of the chain's head LANDING, compiled after the chunk's HALT,
 * or @ref VELO_CANCEL_HEAD_END when the park owes nothing the chain runs
 * (velo_lang_cancel_plan_run_head; since S3 an owner's park inside a Domain
 * and its join parks run their scopes' CANCEL_JOINs too). A chunk whose body
 * holds no `defer` has no table, which is what keeps its bytecode identical to
 * a body that has none.
 */
typedef struct velo_cancel_head {
    uint32_t resume_pc;  /**< The frame's saved pc at the park. */
    uint32_t landing_pc; /**< The chain head, or VELO_CANCEL_HEAD_END. */
} velo_cancel_head_t;

/** A noted park with nothing to run on a cancel (today's behaviour). */
#define VELO_CANCEL_HEAD_END UINT32_MAX

/**
 * @struct velo_local_entry_t
 * @brief One local SLOT of a chunk: the name it was bound to, the pc from which
 *        it holds that binding, and its static type (D0 slice 4).
 *
 * The table IS the slot table — @c nlocals is the frame size @ref
 * frame_locals_alloc allocates, so there is no second count to drift from it.
 * Recorded UNCONDITIONALLY on every compile, per DEC-D0-DEBUGINFO (a): a
 * compile flag would save a few kB of RAM (the VM always compiles from source
 * in-process — there is no serialized-chunk path) at the price of a second
 * compile path and the "no locals — recompile" first experience `-g` has
 * trained everyone to hate. The position table above is already unconditional
 * and is larger.
 *
 * THREE PROPERTIES OF THE COMPILER'S SLOT ALLOCATION make this a faithful
 * record rather than an approximation, and all three are load-bearing:
 *
 * - **Slots are never popped, rewound or reset** (see @c local_append), so the
 *   name -> slot map is FLAT and function-wide. There is no scope tree to
 *   represent.
 * - **`local_define` dedupes by name**, so one name is one slot for the whole
 *   function and no slot ever hosts two names. There is no shadowing to
 *   represent either.
 * - **Compiler temporaries are appended with an EMPTY name**, so a row with
 *   @c len 0 is an anonymous slot a debugger shows as `<temp N>` or skips. It
 *   is never a user's variable.
 */
typedef struct velo_local_entry {
    /** Borrowed name slice (the AST's, exactly as @ref velo_lang_function_t's
     *  @c name is), NOT NUL-terminated. @c len 0 = a compiler temporary. */
    const char *name;
    uint32_t len;
    /** Where the instruction that BINDS this slot sits — @c count at the moment
     * the binding was created, which is the `STORE` for a `let` and the
     * `FOR_ITER` for a loop variable. A frame holds the slot's value once its
     * pc has moved PAST it, which is what stops "every local, `None` until
     * assigned" being the whole answer at a stop near the top of a body.
     *
     * ZERO IS A PARAMETER (or a lambda capture) — bound by the CALLER before
     * the body's first instruction, and therefore in scope everywhere. That is
     * a category, not a sentinel: no body binding can land at 0, because every
     * binding form emits its value before defining the slot. */
    uint32_t first_defined_at;
    /** The slot's static type, borrowed from the checker's type arena and kept
     * alive across the run exactly as @c print_types below is. NULL for a
     * compiler temporary and for a binding the checker records no type on
     * (the compiler requires a checked program). */
    const struct velo_lang_type *type;
    /* A name bound again at a kind its row does not admit (a str then an
     * int; a struct then a sum) gets a NEW row, a fresh slot:
     * every row has ONE static kind for its whole life, as native has one C
     * variable per (name, identity). The compiler resolves a USE to the newest
     * row of the name whose kind is the use's recorded kind (the checker's flow
     * merge decides which binding a read past a match sees: a capture that
     * shadows a parameter in an arm that diverges, or the capture itself when
     * the arm is the live one), else the newest row; the debugger hides a row
     * shadowed at the frame's pc. */
    /** The slot's STATIC KIND: what the 8-byte slot holds.
     * `velo_lang_slot_kind_of_type(type)` for a typed row (so VELO_LT_ANY, a
     * cell, for an untyped one, VELO_LT_HANDLE for an `@extern` handle) --
     * except a compiler temporary that holds what no type names: a
     * generator-handle temporary is
     * @ref VELO_VM_KIND_GEN, and a comprehension's binder, whose element
     * type the checker records on no node, carries the element kind the
     * compiler derived from the iterable (`type` stays NULL there), and a
     * call argument evaluated ahead of its place carries the kind it was
     * pushed at (a widened int is FLOAT; `type` NULL). THE
     * column the kind walker (vm_kinds.c) reads for a LOAD / STORE; a row's
     * @c type is the debugger's. A CELL-kinded row (a sum, protocol, error
     * union, ANY: two 8-byte slots, slot.h's inline pair) is
     * followed by its HI twin, a nameless row of kind @ref VELO_VM_KIND_HI
     * that holds the pair's second slot; the row's index is the pair's
     * first slot and every LOAD_W / STORE_W names it. (Named slot_kind,
     * not kind, so the tag-read gate's `.kind` rule never mistakes it for
     * a value tag.) */
    velo_vm_kind_t slot_kind;
} velo_local_entry_t;

/**
 * @enum velo_opcode_t
 * @brief VM instructions, generated from vm_ops.spec.
 *
 * Every opcode is a row `VELO_OP(NAME, pops, pushes, ARG_KIND, "doc")` in a
 * per-family spec file (velo/lang/vm_ops_<family>.spec) and its enumerator is
 * VELO_OP_<NAME>. The full per-opcode documentation (stack effect, @c arg
 * packing) lives beside the row there. The numeric values follow the include
 * order in vm_ops.spec; BREAK is last.
 */
typedef enum velo_opcode {
#define VELO_OP(name, pops, pushes, argk, doc) VELO_OP_##name,
#include "velo/lang/vm_ops.spec"
#undef VELO_OP
} velo_opcode_t;

/** The number of opcodes. BREAK is the last enumerator, so this is exact. */
#define VELO_OP_COUNT ((size_t)VELO_OP_BREAK + 1)

/** @ref velo_op_info_t::pops / @c pushes value for a count that depends on the
 *  operand or a runtime branch (see vm_ops.spec). */
#define VELO_OP_VARIABLE (-1)

/** What an instruction's @c arg means (the ARG_KIND column of vm_ops.spec). */
typedef enum velo_op_arg_kind {
    VELO_OPARG_NONE,   /**< unused. */
    VELO_OPARG_CONST,  /**< index into the chunk's constant pool. */
    VELO_OPARG_LOCAL,  /**< local slot. */
    VELO_OPARG_TARGET, /**< jump target (an instruction index). */
    VELO_OPARG_COUNT,  /**< an element / argument / index count. */
    VELO_OPARG_FLAG,   /**< a mode or flag selecting a variant. */
    VELO_OPARG_INDEX,  /**< index into a chunk table (sdecls, fns, fields ...).
                        */
    VELO_OPARG_KIND,   /**< a static type kind. */
    VELO_OPARG_PACKED, /**< several fields packed by a macro below. */
} velo_op_arg_kind_t;

/** One opcode's static facts, generated from vm_ops.spec. */
typedef struct velo_op_info {
    const char *name; /**< "ADD_INT" -- the enumerator without VELO_OP_. */
    int8_t pops;      /**< gross values popped, or @ref VELO_OP_VARIABLE. */
    int8_t pushes;    /**< gross values pushed, or @ref VELO_OP_VARIABLE. */
    uint8_t arg_kind; /**< A @ref velo_op_arg_kind_t. */
    const char *doc;  /**< One-line ASCII summary. */
} velo_op_info_t;

/** The table row for @p op, or NULL when @p op is not an opcode. */
const velo_op_info_t *velo_op_info(unsigned op);

/** The opcode's name ("ADD_INT"), or "?" when @p op is not an opcode. */
const char *velo_op_name(unsigned op);

/* Anchors on the numbering, on top of the "BREAK is last" assert below: the
 * include order in vm_ops.spec fixes these, and vmdebug.c's displacement
 * depends on BREAK's value. Opcodes are never persisted, so adding one is
 * legitimate -- but it costs three edits here and in test_bytecode_ops.c
 * (BREAK, COUNT), which is the point: a renumbering must be deliberate. */
_Static_assert(VELO_OP_CONST == 0, "VELO_OP_CONST must stay opcode 0");
_Static_assert(VELO_OP_ADD_INT == 11, "opcode numbering moved (vm_ops.spec)");
_Static_assert(VELO_OP_BREAK == 225, "opcode numbering moved (vm_ops.spec)");
_Static_assert(VELO_OP_COUNT == 226, "opcode count changed (vm_ops.spec)");

/** SHARED_NEW's and SHARED_OF's arg: a set (SHARED_NEW only) and how its keys
 *  and values are held (velo_lang_shared_keys_t / _values_t, shared_coll.h). */
#define VELO_SHARED_NEW_ARG(is_set, keys, values)                              \
    (((is_set) ? 1 : 0) | ((int32_t)(keys) << 1) | ((int32_t)(values) << 3))
#define VELO_SHARED_NEW_IS_SET(arg) (((arg) & 1) != 0)
#define VELO_SHARED_NEW_KEYS(arg) (((arg) >> 1) & 3)
#define VELO_SHARED_NEW_VALUES(arg) (((arg) >> 3) & 3)

/** SERVED's arg: the velo_lang_served_op_t @p op (3 bits), the
 *  velo_lang_shared_op_t @p aug of an UPDATE (8 bits), whether its operand
 *  is a float, and the static kind @p kind the answer is pushed as. */
#define VELO_SERVED_ARG(op, aug, is_float, kind)                               \
    ((int32_t)(op) | ((int32_t)(aug) << 3) | ((is_float) ? (1 << 11) : 0) |    \
     ((int32_t)(kind) << 12))
#define VELO_SERVED_OP(arg) ((arg) & 7)
#define VELO_SERVED_AUG(arg) (((arg) >> 3) & 0xff)
#define VELO_SERVED_IS_FLOAT(arg) (((arg) & (1 << 11)) != 0)
#define VELO_SERVED_KIND(arg) (((arg) >> 12) & 0xff)

/** SHARED_UPDATE's arg: the velo_lang_shared_op_t @p op, whether the value
 *  is a float, and whether the handle is a shared List (its key an index;
 *  shared_coll.h). */
#define VELO_SHARED_UPDATE_ARG(op, is_float, is_list)                          \
    ((int32_t)(op) | ((is_float) ? 0x100 : 0) | ((is_list) ? 0x200 : 0))
#define VELO_SHARED_UPDATE_OP(arg) ((arg) & 0xff)
#define VELO_SHARED_UPDATE_IS_FLOAT(arg) (((arg) & 0x100) != 0)
#define VELO_SHARED_UPDATE_IS_LIST(arg) (((arg) & 0x200) != 0)

/** SHARED_BULK's op: what the bulk op does to the shared handle. */
#define VELO_SHARED_BULK_STORE 0     /**< `|=` / `update` */
#define VELO_SHARED_BULK_REMOVE 1    /**< `-=` */
#define VELO_SHARED_BULK_INTERSECT 2 /**< `&=` */
#define VELO_SHARED_BULK_EXTEND 3    /**< a shared List's `extend` */
/** SHARED_BULK's source: how the popped plain source holds its entries. */
#define VELO_SHARED_BULK_SRC_SET 0   /**< a Set's elements */
#define VELO_SHARED_BULK_SRC_LIST 1  /**< a List's elements */
#define VELO_SHARED_BULK_SRC_DICT 2  /**< a Dict's keys and values */
#define VELO_SHARED_BULK_SRC_PAIRS 3 /**< a List of (key, value) tuples */
/** SHARED_BULK's arg: the op, the source, and the static kind of the shared
 *  collection's keys (a Set's elements) at bit 4 and of a Dict's values (a
 *  shared List's elements) at bit 12 (velo_lang_type_kind_t), which a
 *  List's elements are read as. */
#define VELO_SHARED_BULK_ARG(op, src, key_kind, value_kind)                    \
    ((int32_t)(op) | ((int32_t)(src) << 2) | ((int32_t)(key_kind) << 4) |      \
     ((int32_t)(value_kind) << 12))
#define VELO_SHARED_BULK_OP(arg) ((arg) & 3)
#define VELO_SHARED_BULK_SRC(arg) (((arg) >> 2) & 3)
#define VELO_SHARED_BULK_KEY_KIND(arg) (((arg) >> 4) & 0xff)
#define VELO_SHARED_BULK_VALUE_KIND(arg) (((arg) >> 12) & 0xff)

/** SHARED_COPY's arg: a set, and the static kinds (velo_lang_type_kind_t)
 *  of its keys (a Set's elements) at bit 1 and of a Dict's values (a List's
 *  elements) at bit 9, the stamps of the plain copy; bit 17 marks a shared
 *  List (VELO_SHARED_COPY_LIST_ARG). */
#define VELO_SHARED_COPY_ARG(is_set, key_kind, value_kind)                     \
    (((is_set) ? 1 : 0) | ((int32_t)(key_kind) << 1) |                         \
     ((int32_t)(value_kind) << 9))
#define VELO_SHARED_COPY_LIST_ARG(elem_kind)                                   \
    ((1 << 17) | ((int32_t)(elem_kind) << 9))
/** SHARED_LIST_SLICE's arg: which bounds the slice names and the List's
 *  element kind (the copy-out of a str element). */
#define VELO_SHARED_SLICE_ARG(has_lo, has_hi, elem_kind)                       \
    (((has_lo) ? 1 : 0) | ((has_hi) ? 2 : 0) | ((int32_t)(elem_kind) << 2))
#define VELO_SHARED_SLICE_HAS_LO(arg) (((arg) & 1) != 0)
#define VELO_SHARED_SLICE_HAS_HI(arg) (((arg) & 2) != 0)
#define VELO_SHARED_SLICE_ELEM_KIND(arg) (((arg) >> 2) & 0xff)
#define VELO_SHARED_COPY_IS_SET(arg) (((arg) & 1) != 0)
#define VELO_SHARED_COPY_IS_LIST(arg) (((arg) >> 17 & 1) != 0)
#define VELO_SHARED_COPY_KEY_KIND(arg) (((arg) >> 1) & 0xff)
#define VELO_SHARED_COPY_VALUE_KIND(arg) (((arg) >> 9) & 0xff)

/** MAKE_RANGE's arg: the bound count (1..3), with VELO_MAKE_RANGE_LOOP when
 *  the range is a `for` header's own call (its iterator slot is its only
 *  holder, so the loop frees it when it runs out). */
#define VELO_MAKE_RANGE_LOOP 0x100
#define VELO_MAKE_RANGE_ARGC(arg) ((arg) & 0xff)

/** MAKE_CHAN's arg when the capacity is the int on top of the stack. */
#define VELO_CHAN_CAP_ON_STACK (-1)

/** One instruction: an opcode plus a single integer operand (unused by ops
 *  that take none). */
typedef struct velo_instr {
    uint8_t op;    /**< A @ref velo_opcode_t. */
    uint8_t flags; /**< VELO_INSTR_* bits, 0 for most instructions. */
    int32_t arg;   /**< Const index / local slot / jump target, per opcode. */
} velo_instr_t;

/** A CALL / CALL_VALUE / CALL_METHOD the recursion plan names a guard point
 *  (velo/lang/recursion_plan.h): the frame budget is checked here; any other
 *  call is checked only against the hard cap above it. */
#define VELO_INSTR_DEPTH_GUARD 0x01
/** An IO_READ, IO_WRITE, PRINT, FOR_ITER or an offload row's CALL_NATIVE at
 *  a FILE PARK SITE (velo/lang/file_park_plan.h): it parks under the file
 *  latch. */
#define VELO_INSTR_FILE_PARK 0x02
/** A CALL that names regions for its callee's destination parameters (MM v4
 *  slice C, the exit plan's ll_calls): one INT per bit of the callee chunk's
 *  @c ll_dests sits above its arguments (VELO_OP_LL_DEST pushed each), and
 *  the call stores them in the callee frame's hidden locals from
 *  @c ll_dest_base. */
#define VELO_INSTR_LL_DESTS 0x04
/** A CALL of a struct's method with its receiver as the first argument
 *  (a destination method call, which takes no CALL_METHOD): a None receiver
 *  faults as CALL_METHOD's does, naming the callee. */
#define VELO_INSTR_METHOD_RECV 0x08
/* A CALL of a parallel comprehension's chunk task (ast.h par_fill): when
 * velo_par_may_fan_out(), its chunks run through velo_par_fill in sub-VMs
 * (vm_par.inc); otherwise it is the plain call it reads as. */
#define VELO_INSTR_PAR_FILL 0x10

/** A long-lived op's region operand (LL_COPY, LL_CONCAT, LL_MAKE_STRUCT,
 *  APPEND_STR's placed form): @p low is the op's own operand;
 *  @p dslot1 is 0 for the frame's own long-lived region, else 1 + the hidden
 *  local that holds the region the call named for the store's destination
 *  parameter (MM v4 slice C). */
#define VELO_LL_ARG(low, dslot1) ((int32_t)(low) | ((int32_t)(dslot1) << 16))
#define VELO_LL_LOW(arg) ((arg) & 0xffff)
#define VELO_LL_DSLOT1(arg) ((arg) >> 16)

/* THE OPCODE SPACE'S HEADROOM, asserted rather than remembered. `op` is a
 * uint8_t, so every store into it is a truncating cast — the compiler's `emit`
 * has always done one, and D0 slice 2 added the first such store OUTSIDE the
 * compiler (a debugger patching VELO_OP_BREAK over an instruction). Since
 * VELO_OP_BREAK is the last enumerator, this one assert covers the whole
 * enum. */
_Static_assert(VELO_OP_BREAK <= 255,
               "the opcode enum has outgrown velo_instr_t::op (uint8_t)");

/* VELO_OP_IN's arg is VELO_IN_ARG(flag, key kind, container kind) ):
 * the high 8 bits are the container's
 * static type kind, which OP_IN dispatches on instead of the runtime tag (the
 * compiler refuses an unrecorded one, so there is no tag fallback); the low
 * 24 bits (VELO_CONTAINER_COUNT's half) pack the FLAG byte -- 1 = `int in
 * bytes` byte membership (the key is an int 0..255 to find among the
 * container's bytes), 0 = the container-typed test (substring/subsequence,
 * element, key) -- and, above it, the KEY's static kind (its rtype), which
 * the list arm compares each element against instead of the key's tag.
 * Every kind fits a byte (VELO_LT_KIND_COUNT). */
#define VELO_OP_IN_BYTE 1
#define VELO_IN_ARG(flag, key_kind, kind)                                      \
    VELO_CONTAINER_ARG(((uint32_t)(flag) & 0xFFu) |                            \
                           (((uint32_t)(uint8_t)(key_kind)) << 8),             \
                       kind)
#define VELO_IN_FLAG(arg) ((int32_t)((uint32_t)(arg) & 0xFFu))
#define VELO_IN_KEY_KIND(arg)                                                  \
    ((velo_lang_type_kind_t)(((uint32_t)(arg) >> 8) & 0xFFu))

/* VELO_OP_EQ_VALUE packs the negate flag (bit 0: 1 = `!=`) with an offset
 * (the upper bits) into the chunk's eq_descs table holding the operands'
 * equality descriptor: the checker admits a container `==`
 * only between two of the SAME value_eq_ok type, so one descriptor drives
 * the structural walk (value_equal) for both sides, never a value tag. */
#define VELO_EQ_VALUE_ARG(offset, negate)                                      \
    ((int32_t)(((uint32_t)(offset) << 1) | ((negate) ? 1u : 0u)))
#define VELO_EQ_VALUE_NEGATE(arg) (((uint32_t)(arg) & 1u) != 0u)
#define VELO_EQ_VALUE_OFFSET(arg) ((int32_t)((uint32_t)(arg) >> 1))

/* VELO_OP_EQ_OPT and VELO_OP_EQ_OPT_PTR pack the negate flag (bit 0: 1 =
 * `!=`) with the optional's PAYLOAD kind (the upper bits). */
#define VELO_EQ_OPT_ARG(kind, negate)                                          \
    ((int32_t)(((uint32_t)(uint8_t)(kind) << 1) | ((negate) ? 1u : 0u)))
#define VELO_EQ_OPT_NEGATE(arg) (((uint32_t)(arg) & 1u) != 0u)
#define VELO_EQ_OPT_KIND(arg)                                                  \
    ((velo_lang_type_kind_t)(((uint32_t)(arg) >> 1) & 0xFFu))

/* VELO_OP_WIDEN packs the BARE kind it reads its one-slot operand as (the
 * low byte) with the CELL kind it makes (the next byte; the walker's pushed
 * kind -- the pair's bytes are the same for every cell kind).
 * VELO_OP_NARROW's arg is the bare kind alone (a KIND arg). */
#define VELO_WIDEN_ARG(bare, cell)                                             \
    ((int32_t)(((uint32_t)(uint8_t)(bare)) | ((uint32_t)(uint8_t)(cell) << 8)))
#define VELO_WIDEN_BARE(arg) ((velo_lang_type_kind_t)((uint32_t)(arg) & 0xFFu))
#define VELO_WIDEN_CELL(arg)                                                   \
    ((velo_lang_type_kind_t)(((uint32_t)(arg) >> 8) & 0xFFu))

/* VELO_OP_MATCH_TYPE packs the sdecls index (the low 24 bits) with the
 * subject's WIDTH (bit 24: 1 = a two-slot cell, 0 = a bare struct pointer),
 * the arm reads the tag off the pair, or the decl off the
 * pointer, by the compiler's static answer. */
#define VELO_MATCH_TYPE_ARG(sdecl, wide)                                       \
    ((int32_t)(((uint32_t)(sdecl) & 0x00FFFFFFu) | ((wide) ? 1u << 24 : 0u)))
#define VELO_MATCH_TYPE_SDECL(arg) ((int32_t)((uint32_t)(arg) & 0x00FFFFFFu))
#define VELO_MATCH_TYPE_WIDE(arg) ((((uint32_t)(arg) >> 24) & 1u) != 0u)

/* VELO_OP_CALL_VALUE packs the argument COUNT (the low 16 bits) with the
 * argument SLOTS (the next 16: argc plus one per cell-kinded argument, read
 * off the function type's parameter list). */
#define VELO_CALL_VALUE_ARG(argc, slots)                                       \
    ((int32_t)(((uint32_t)(argc) & 0xFFFFu) | ((uint32_t)(slots) << 16)))
#define VELO_CALL_VALUE_ARGC(arg) ((int)((uint32_t)(arg) & 0xFFFFu))
#define VELO_CALL_VALUE_SLOTS(arg) ((int)(((uint32_t)(arg) >> 16) & 0xFFFFu))

/* MAKE_SET / SET_FROM_LIST / MAKE_LIST pack the element count (low 24 bits)
 * with the container's static element type kind (high 8 bits), so the VM
 * stamps the built set's / list's elem_kind without reading a value tag
 * (de-box C); MAKE_DICT packs three fields,
 * VELO_DICT_ARG below. A literal over VELO_CONTAINER_MAX_COUNT elements is a
 * compile error (compiler.c), never a silent truncation. */
#define VELO_CONTAINER_MAX_COUNT 0x00FFFFFF
#define VELO_CONTAINER_ARG(count, kind)                                        \
    ((int32_t)(((uint32_t)((uint8_t)(kind)) << 24) |                           \
               ((uint32_t)(count) & 0x00FFFFFFu)))
#define VELO_CONTAINER_COUNT(arg) ((int32_t)((uint32_t)(arg) & 0x00FFFFFFu))
#define VELO_CONTAINER_KIND(arg)                                               \
    ((velo_lang_type_kind_t)(((uint32_t)(arg) >> 24) & 0xFFu))

/* FOR_ITER packs its exit target (low 24 bits, VELO_CONTAINER_COUNT) with the
 * iterable's static kind (7 bits) and the ELEMENT'S WIDTH (the top bit)
 * says whether the loop variable's static kind is a CELL (two
 * slots: a `List[Shape]`'s element) or bare. The arm reads the element out
 * of the container by the container's RUNTIME stamp and pushes it at the
 * SITE's width (vm_frame.inc's vm_push_elem); the bare kind rides the stamp. A
 * kind fits 7 bits (asserted below). */
#define VELO_FOR_ITER_ARG(target, kind, wide)                                  \
    ((int32_t)((((uint32_t)(wide) ? 0x80000000u : 0u)) |                       \
               ((uint32_t)((uint8_t)(kind) & 0x7Fu) << 24) |                   \
               ((uint32_t)(target) & 0x00FFFFFFu)))
#define VELO_FOR_ITER_KIND(arg)                                                \
    ((velo_lang_type_kind_t)(((uint32_t)(arg) >> 24) & 0x7Fu))
#define VELO_FOR_ITER_WIDE(arg) (((uint32_t)(arg) & 0x80000000u) != 0u)
_Static_assert(VELO_LT_KIND_COUNT <= 128,
               "a velo_lang_type_kind_t no longer fits VELO_FOR_ITER_ARG's "
               "7 bits");

/* VELO_OP_CHAN_RECV_TIMED's `arg`: VELO_CONTAINER_ARG's print_types offset
 * (low 24 bits) and element kind (7 bits, as VELO_FOR_ITER_ARG's), and in the
 * top bit whether the timeout operand may be None (an `int | None` or the
 * literal None, read as VELO_LANG_TIMEOUT_NONE: velo/lang/io_timeout.h). */
#define VELO_CHAN_RECV_TIMED_ARG(count, kind, may_be_none)                     \
    ((int32_t)((((uint32_t)(may_be_none) ? 0x80000000u : 0u)) |                \
               ((uint32_t)((uint8_t)(kind) & 0x7Fu) << 24) |                   \
               ((uint32_t)(count) & 0x00FFFFFFu)))
#define VELO_CHAN_RECV_TIMED_KIND(arg) VELO_FOR_ITER_KIND(arg)
#define VELO_CHAN_RECV_TIMED_MAY_BE_NONE(arg) VELO_FOR_ITER_WIDE(arg)
/* VELO_OP_CHAN_ASK_TIMED's `arg`: CHAN_RECV_TIMED's packing over the REQUEST
 * element's print_types offset and kind (CHAN_ASK's pair). */
#define VELO_CHAN_ASK_TIMED_ARG(count, kind, may_be_none)                      \
    VELO_CHAN_RECV_TIMED_ARG(count, kind, may_be_none)
#define VELO_CHAN_ASK_TIMED_KIND(arg) VELO_CHAN_RECV_TIMED_KIND(arg)
/* The print_types offset: the low 24 bits, as VELO_CONTAINER_COUNT reads. */
#define VELO_CHAN_ASK_TIMED_COUNT(arg) VELO_CONTAINER_COUNT(arg)
#define VELO_CHAN_ASK_TIMED_MAY_BE_NONE(arg)                                   \
    VELO_CHAN_RECV_TIMED_MAY_BE_NONE(arg)

/* The operand slots a `for` keeps under its element while it runs: the
 * iterable and the iteration index, plus -- for a Dict or Set (static kind
 * @p kind) -- between them the collection's structural version as the first
 * step read it (velo_cgkeyed_ver), which every later step compares:
 * [iterable, version, idx]. Read by the compiler (the pushes, a `break`'s
 * pops), FOR_ITER / FOR_VAL (vm_ops_list.inc, vm_ops_keyed.inc) and the kind
 * walker (vm_kinds.c). */
#define VELO_FOR_ITER_SLOTS(kind)                                              \
    (((kind) == VELO_LT_DICT || (kind) == VELO_LT_SET) ? 3 : 2)

/* INDEX packs the base's static kind (low byte: which container arm runs)
 * with the SITE's element kind (bits 8..15): the width the
 * element is pushed at and the walker's cross-check against the result row.
 * FOR_VAL packs the same pair for `for k, v in d` (the dict's kind, the
 * value's). LIST_POP's arg IS the element's site kind. */
#define VELO_INDEX_ARG(base, elem)                                             \
    ((int32_t)((((uint32_t)(elem) & 0xFFu) << 8) | ((uint32_t)(base) & 0xFFu)))
#define VELO_INDEX_BASE(arg) ((velo_lang_type_kind_t)((uint32_t)(arg) & 0xFFu))
#define VELO_INDEX_ELEM(arg)                                                   \
    ((velo_lang_type_kind_t)(((uint32_t)(arg) >> 8) & 0xFFu))

/* A keyed op whose KEY operand is a two-slot cell (a by-value `T | None`
 * key, docs/composite-keys-design.md) sets bit 24 of its arg: DICT_GET,
 * DICT_SETDEFAULT, DICT_POP, DICT_POP_OR, DICT_DEL, MATCH_HASKEY, and INDEX /
 * SET_INDEX over a Dict. Every other field of those args sits below it. */
#define VELO_KEY_CELL_BIT (1u << 24)
#define VELO_KEY_CELL_ARG(arg, cell)                                           \
    ((int32_t)((uint32_t)(arg) | ((cell) ? VELO_KEY_CELL_BIT : 0u)))
#define VELO_KEY_SLOTS(arg)                                                    \
    (((uint32_t)(arg) & VELO_KEY_CELL_BIT) != 0u ? 2 : 1)
#define VELO_KEY_ARG_LOW(arg) ((int32_t)((uint32_t)(arg) & ~VELO_KEY_CELL_BIT))

/* MAKE_TUPLE (DEC-412-S3-4 (b)) builds a HETEROGENEOUS tuple:
 * its arg packs the arity (low 12 bits) with the offset (upper 20 bits) of the
 * tuple's per-position kind descriptor in the chunk's interned tuple_kinds
 * table -- the 8-bit kind half of VELO_CONTAINER_ARG cannot carry one. The VM
 * reads tuple_kinds[offset .. offset+arity]. A literal whose arity or offset
 * does not fit is compiled as MAKE_LIST stamped ANY instead (every position a
 * cell kind: always correct), never truncated. */
#define VELO_TUPLE_MAX_ARITY 0x00000FFF
#define VELO_TUPLE_MAX_OFFSET 0x000FFFFF
#define VELO_TUPLE_ARG(offset, arity)                                          \
    ((int32_t)(((uint32_t)(offset) << 12) |                                    \
               ((uint32_t)(arity) & (uint32_t)VELO_TUPLE_MAX_ARITY)))
#define VELO_TUPLE_ARITY(arg)                                                  \
    ((size_t)((uint32_t)(arg) & (uint32_t)VELO_TUPLE_MAX_ARITY))
#define VELO_TUPLE_OFFSET(arg) ((size_t)((uint32_t)(arg) >> 12))

/* MAKE_DICT packs THREE fields: the pair count (low 20 bits),
 * the dict's static KEY kind (6 bits) and its static VALUE kind (6 bits), so
 * the VM stamps both key_kind and value_kind -- what a key slot and a value
 * slot mean (dict.h) -- without reading a value tag. A kind is a
 * velo_lang_type_kind_t (asserted to fit 6 bits below); a literal over
 * VELO_DICT_MAX_PAIRS pairs is a compile error (compiler.c), never a silent
 * truncation. */
#define VELO_DICT_MAX_PAIRS 0x000FFFFF
#define VELO_DICT_ARG(count, kkind, vkind)                                     \
    ((int32_t)((((uint32_t)(kkind) & 0x3Fu) << 26) |                           \
               (((uint32_t)(vkind) & 0x3Fu) << 20) |                           \
               ((uint32_t)(count) & (uint32_t)VELO_DICT_MAX_PAIRS)))
#define VELO_DICT_COUNT(arg)                                                   \
    ((int32_t)((uint32_t)(arg) & (uint32_t)VELO_DICT_MAX_PAIRS))
#define VELO_DICT_KEY_KIND(arg)                                                \
    ((velo_lang_type_kind_t)(((uint32_t)(arg) >> 26) & 0x3Fu))
#define VELO_DICT_VALUE_KIND(arg)                                              \
    ((velo_lang_type_kind_t)(((uint32_t)(arg) >> 20) & 0x3Fu))
_Static_assert(VELO_LT_KIND_COUNT <= 64,
               "a velo_lang_type_kind_t no longer fits VELO_DICT_ARG's 6 bits");

/* An Array element STORE carries the stored value's STATIC kind
 * (docs/vm-debox-design.md §R1 row 6): velo_lang_array_set reads the
 * payload field that kind names (`.as.f` / `.as.b` / `.as.i`) instead of the
 * value's runtime tag. The kind rides bits 8..15 above the op's own low byte
 * -- TENSOR_INDEX_SET's index count, or SET_INDEX's base kind. SET_INDEX packs
 * a value kind only when its base is an Array, so every other SET_INDEX keeps
 * the bare base kind it always had (VELO_LT_ANY is 0). */
#define VELO_STORE_ARG(low, vkind)                                             \
    ((int32_t)((((uint32_t)(vkind) & 0xFFu) << 8) | ((uint32_t)(low) & 0xFFu)))
#define VELO_STORE_LOW(arg) ((int32_t)((uint32_t)(arg) & 0xFFu))
#define VELO_STORE_VALUE_KIND(arg)                                             \
    ((velo_lang_type_kind_t)(((uint32_t)(arg) >> 8) & 0xFFu))
_Static_assert(VELO_LT_KIND_COUNT <= 256,
               "a velo_lang_type_kind_t no longer fits VELO_STORE_ARG's byte");

/* TENSOR_BINOP_SCALAR packs the operator (bits 2..) with which SIDE the
 * scalar is on (bit 0: 1 = the scalar is the RIGHT operand) and the scalar's
 * STATIC class (bit 1: 1 = float, 0 = int) -- the arm builds
 * the kernel's scalar value from its one slot by that class, never a tag. */
#define VELO_TENSOR_SCALAR_ARG(op, scalar_right, scalar_float)                 \
    ((int32_t)(((uint32_t)(op) << 2) | ((scalar_float) ? 2u : 0u) |            \
               ((scalar_right) ? 1u : 0u)))
#define VELO_TENSOR_SCALAR_OP(arg) ((int)((uint32_t)(arg) >> 2))
#define VELO_TENSOR_SCALAR_RIGHT(arg) (((uint32_t)(arg) & 1u) != 0u)
#define VELO_TENSOR_SCALAR_FLOAT(arg) (((uint32_t)(arg) & 2u) != 0u)

/* SPAWN packs the callee's function index (low 24 bits — a program has nothing
 * like 16M tasks) with two flags: whether a `priority <expr>` band was pushed
 * BEFORE the call's arguments, and whether this is a PARALLEL-FOR-synthesized
 * spawn. The band cannot ride the operand alone, because it is an arbitrary
 * expression rather than a constant; the flag is what tells the VM there is
 * one more value under the arguments to pop. Same packing idea as
 * VELO_CONTAINER_ARG above.
 *
 * THE PFOR BIT IS A CROSSING RULE, NOT A SCHEDULING ONE. A
 * spawned `Array`/`Tensor` ARGUMENT is SNAPSHOTTED into the child (the
 * call-by-value rule every other by-reference argument follows, and what the
 * C backend's region copy does) — EXCEPT for a parallel-for child, whose
 * shared result buffer crosses BY POINTER on purpose (children write disjoint
 * slots and the Domain drain is the join barrier). The exception is keyed on
 * the SPAWN, exactly as the checker's array_fence exception is keyed on the
 * AST's `pfor_spawn` marker — and the marker is an AST property the compiler
 * erases, so it has to be carried here for the VM to key on the same thing the
 * checker did. Keying on "the argument is an Array" instead would share EVERY
 * Array argument, silently, which is the data race the marker exists to
 * confine.
 *
 * THE REMOTE BIT IS THE PLACEMENT RULE, a third flag beside
 * the two above and deliberately NOT the pfor bit re-read: the checker's
 * classification (velo/lang/placement.h, velo_lang_spawn_placement — the
 * ONE predicate both backends read) says whether this child may be queued
 * on another core, and the compiler bakes its answer here because the AST
 * is gone by the time VELO_OP_SPAWN runs. Today the two bits coincide (a
 * parallel-for child is the only remote-safe spawn); S2 widens placement
 * to children that are not pfor at all, so a reader that keyed placement
 * on the pfor bit would silently stop agreeing with the C backend then.
 * The VM arm reads it ONLY to choose the velo__nursery_spawn_on target;
 * with one core booted the target is NULL and nothing changes. */
#define VELO_SPAWN_PRIORITY_BIT 0x01000000u
#define VELO_SPAWN_PFOR_BIT 0x02000000u
#define VELO_SPAWN_REMOTE_BIT 0x04000000u
#define VELO_SPAWN_ARG(fn, has_priority, is_pfor, is_remote)                   \
    ((int32_t)(((uint32_t)(fn) & 0x00FFFFFFu) |                                \
               ((has_priority) ? VELO_SPAWN_PRIORITY_BIT : 0u) |               \
               ((is_pfor) ? VELO_SPAWN_PFOR_BIT : 0u) |                        \
               ((is_remote) ? VELO_SPAWN_REMOTE_BIT : 0u)))
#define VELO_SPAWN_FN(arg) ((int32_t)((uint32_t)(arg) & 0x00FFFFFFu))

/* VELO_OP_DEEPCOPY's arg is VELO_DEEPCOPY_ARG(row, spawn_arg): the
 * print_types row in the low 24 bits, and a bit marking a spawn argument's
 * copy taken where the argument is evaluated (velo_ast_bind_copy_shows), whose
 * refusal then reads as the spawn's own. */
#define VELO_DEEPCOPY_SPAWN_ARG_BIT 0x01000000u
#define VELO_DEEPCOPY_ARG(row, spawn_arg)                                      \
    ((int32_t)(((uint32_t)(row) & 0x00FFFFFFu) |                               \
               ((spawn_arg) ? VELO_DEEPCOPY_SPAWN_ARG_BIT : 0u)))
#define VELO_DEEPCOPY_ROW(arg) ((int32_t)((uint32_t)(arg) & 0x00FFFFFFu))
#define VELO_DEEPCOPY_IS_SPAWN_ARG(arg)                                        \
    (((uint32_t)(arg) & VELO_DEEPCOPY_SPAWN_ARG_BIT) != 0u)

/* VELO_OP_AWAIT's arg is VELO_AWAIT_ARG(kind, view): the result's slot kind in
 * the low byte, and above it `view`: 0 for a plain await (whose arg is then its
 * kind alone), else 1 + the sdecls index of the fault value's decl for
 * `await h ! TaskFault`. */
#define VELO_AWAIT_ARG(kind, view)                                             \
    ((int32_t)((uint32_t)(kind) | ((uint32_t)(view) << 8)))
#define VELO_AWAIT_KIND(arg) ((velo_vm_kind_t)((uint32_t)(arg) & 0xFFu))
#define VELO_AWAIT_VIEW(arg) ((int32_t)((uint32_t)(arg) >> 8))
#define VELO_SPAWN_HAS_PRIORITY(arg)                                           \
    (((uint32_t)(arg) & VELO_SPAWN_PRIORITY_BIT) != 0u)
#define VELO_SPAWN_IS_PFOR(arg) (((uint32_t)(arg) & VELO_SPAWN_PFOR_BIT) != 0u)
#define VELO_SPAWN_IS_REMOTE(arg)                                              \
    (((uint32_t)(arg) & VELO_SPAWN_REMOTE_BIT) != 0u)

/* VELO_OP_DOMAIN_OPEN's `arg` packs three independent compile-time-known
 * booleans, the same idiom as VELO_SPAWN_ARG above: bit 0 says
 * whether the compiler pushed a deadline VALUE for this instruction to pop
 * (test bit 0 specifically, never a bare `arg != 0`: with a second,
 * independent bit set,
 * an isolated-but-unbounded Domain
 * (`Domain(isolate=True)`, no deadline) would read as "has a deadline" and
 * try to pop a value nothing pushed); bit 1 is `isolate` (DEC-CF-1/2) — a
 * checked LITERAL, so it is knowable at compile time and needs no runtime
 * value push of its own, exactly like `VELO_SPAWN_PRIORITY_BIT`'s neighbour
 * `VELO_SPAWN_PFOR_BIT` needs none either. */
#define VELO_DOMAIN_HAS_DEADLINE_BIT 0x01u
#define VELO_DOMAIN_ISOLATE_BIT 0x02u
/* bit 2: the compiler pushed a memory budget (`memory=`, bytes) above the
 * deadline, for OPEN to pop first. */
#define VELO_DOMAIN_MEMORY_BIT 0x04u
/* bit 3: the compiler pushed a session id (`session=`) above the deadline and
 * below the memory budget, for OPEN to pop second. */
#define VELO_DOMAIN_SESSION_BIT 0x08u
#define VELO_DOMAIN_ARG(has_deadline, isolate, has_memory, has_session)        \
    ((int32_t)(((has_deadline) ? VELO_DOMAIN_HAS_DEADLINE_BIT : 0u) |          \
               ((isolate) ? VELO_DOMAIN_ISOLATE_BIT : 0u) |                    \
               ((has_memory) ? VELO_DOMAIN_MEMORY_BIT : 0u) |                  \
               ((has_session) ? VELO_DOMAIN_SESSION_BIT : 0u)))
#define VELO_DOMAIN_HAS_SESSION(arg)                                           \
    (((uint32_t)(arg) & VELO_DOMAIN_SESSION_BIT) != 0u)
#define VELO_DOMAIN_HAS_MEMORY(arg)                                            \
    (((uint32_t)(arg) & VELO_DOMAIN_MEMORY_BIT) != 0u)
#define VELO_DOMAIN_HAS_DEADLINE(arg)                                          \
    (((uint32_t)(arg) & VELO_DOMAIN_HAS_DEADLINE_BIT) != 0u)
#define VELO_DOMAIN_IS_ISOLATE(arg)                                            \
    (((uint32_t)(arg) & VELO_DOMAIN_ISOLATE_BIT) != 0u)

/* VELO_OP_SOCK_READ's `arg` packs ONE compile-time-known boolean,
 * the same idiom as VELO_DOMAIN_ARG above: bit 0 says whether the compiler
 * pushed a third `timeout_ms` VALUE for this instruction to pop (a
 * `sock_read(s, n, timeout=...)` call). Only one bit exists today, but a bare
 * `arg != 0` test would repeat VELO_OP_DOMAIN_OPEN's own history — a second,
 * independent bit is what forced that one off a bare nonzero test, so this
 * starts named rather than waiting for the same lesson twice. */
#define VELO_SOCK_READ_HAS_TIMEOUT_BIT 0x01u
/* Bit 1: the call was spelled `sock_read_bytes`, the
 * byte-typed twin. The VM's behaviour is IDENTICAL either way (the minted
 * object is the same binary-safe string, DEC-B-1's shared representation);
 * the bit exists ONLY so a bad-argument FAULT names the function the program
 * actually called -- never a dispatch on the static kind. */
#define VELO_SOCK_READ_IS_BYTES_BIT 0x02u
/* Bit 2: the timeout operand may be None (an `int | None` or the literal
 * None), read as VELO_LANG_TIMEOUT_NONE (velo/lang/io_timeout.h). */
#define VELO_SOCK_READ_MAY_BE_NONE_BIT 0x04u
#define VELO_SOCK_READ_ARG(has_timeout, is_bytes, may_be_none)                 \
    ((int32_t)(((has_timeout) ? VELO_SOCK_READ_HAS_TIMEOUT_BIT : 0u) |         \
               ((is_bytes) ? VELO_SOCK_READ_IS_BYTES_BIT : 0u) |               \
               ((may_be_none) ? VELO_SOCK_READ_MAY_BE_NONE_BIT : 0u)))
#define VELO_SOCK_READ_MAY_BE_NONE(arg)                                        \
    (((uint32_t)(arg) & VELO_SOCK_READ_MAY_BE_NONE_BIT) != 0u)
#define VELO_SOCK_READ_HAS_TIMEOUT(arg)                                        \
    (((uint32_t)(arg) & VELO_SOCK_READ_HAS_TIMEOUT_BIT) != 0u)
#define VELO_SOCK_READ_IS_BYTES(arg)                                           \
    (((uint32_t)(arg) & VELO_SOCK_READ_IS_BYTES_BIT) != 0u)

/* VELO_OP_SOCK_WRITE's `arg`: bit 0 is the SAME message-only
 * "spelled as the `_bytes` twin" flag VELO_SOCK_READ_IS_BYTES_BIT carries
 * above, in its own macro family for the per-opcode-encoding reason the
 * accept family below gives. No has-timeout bit: the compiler always pushes
 * a timeout (the default for an untimed call).
 *
 * Bit 1: the call is `sock_send`. The payload goes out as one length-prefixed
 * frame, every failure (the deadline included) FAULTS, and the result is None
 * instead of `int ! IoError`. */
#define VELO_SOCK_WRITE_IS_BYTES_BIT 0x01u
#define VELO_SOCK_WRITE_FRAMED_BIT 0x02u
/* Bit 2: the timeout operand may be None, as VELO_SOCK_READ_MAY_BE_NONE_BIT
 * (velo/lang/io_timeout.h). */
#define VELO_SOCK_WRITE_MAY_BE_NONE_BIT 0x04u
#define VELO_SOCK_WRITE_ARG(is_bytes, framed, may_be_none)                     \
    ((int32_t)(((is_bytes) ? VELO_SOCK_WRITE_IS_BYTES_BIT : 0u) |              \
               ((framed) ? VELO_SOCK_WRITE_FRAMED_BIT : 0u) |                  \
               ((may_be_none) ? VELO_SOCK_WRITE_MAY_BE_NONE_BIT : 0u)))
#define VELO_SOCK_WRITE_IS_BYTES(arg)                                          \
    (((uint32_t)(arg) & VELO_SOCK_WRITE_IS_BYTES_BIT) != 0u)
#define VELO_SOCK_WRITE_IS_FRAMED(arg)                                         \
    (((uint32_t)(arg) & VELO_SOCK_WRITE_FRAMED_BIT) != 0u)
#define VELO_SOCK_WRITE_MAY_BE_NONE(arg)                                       \
    (((uint32_t)(arg) & VELO_SOCK_WRITE_MAY_BE_NONE_BIT) != 0u)

/* VELO_OP_SOCK_ACCEPT's `arg`. The opcode always has a `timeout_ms` operand
 * above the Socket; bit 0 says that operand may be None (no deadline), as
 * VELO_SOCK_READ_MAY_BE_NONE_BIT. A SEPARATE macro family from the read
 * opcode's: each opcode owns its own `arg` encoding. */
#define VELO_SOCK_ACCEPT_MAY_BE_NONE_BIT 0x01u
#define VELO_SOCK_ACCEPT_ARG(may_be_none)                                      \
    ((int32_t)((may_be_none) ? VELO_SOCK_ACCEPT_MAY_BE_NONE_BIT : 0u))
#define VELO_SOCK_ACCEPT_MAY_BE_NONE(arg)                                      \
    (((uint32_t)(arg) & VELO_SOCK_ACCEPT_MAY_BE_NONE_BIT) != 0u)

/* VELO_OP_SOCK_CONNECT's `arg`: which optional operands sit above the
 * address. */
#define VELO_SOCK_CONNECT_HAS_PORT_BIT 0x01u
#define VELO_SOCK_CONNECT_HAS_TIMEOUT_BIT 0x02u
/* Bit 2: the timeout operand may be None, as VELO_SOCK_READ_MAY_BE_NONE_BIT. */
#define VELO_SOCK_CONNECT_MAY_BE_NONE_BIT 0x04u
#define VELO_SOCK_CONNECT_ARG(has_port, has_timeout, may_be_none)              \
    ((int32_t)(((has_port) ? VELO_SOCK_CONNECT_HAS_PORT_BIT : 0u) |            \
               ((has_timeout) ? VELO_SOCK_CONNECT_HAS_TIMEOUT_BIT : 0u) |      \
               ((may_be_none) ? VELO_SOCK_CONNECT_MAY_BE_NONE_BIT : 0u)))
#define VELO_SOCK_CONNECT_MAY_BE_NONE(arg)                                     \
    (((uint32_t)(arg) & VELO_SOCK_CONNECT_MAY_BE_NONE_BIT) != 0u)
#define VELO_SOCK_CONNECT_HAS_PORT(arg)                                        \
    (((uint32_t)(arg) & VELO_SOCK_CONNECT_HAS_PORT_BIT) != 0u)
#define VELO_SOCK_CONNECT_HAS_TIMEOUT(arg)                                     \
    (((uint32_t)(arg) & VELO_SOCK_CONNECT_HAS_TIMEOUT_BIT) != 0u)

/* VELO_OP_TLS_STEP's `arg` -- UNLIKE VELO_SOCK_READ_ARG
 * above, this opcode's `arg` was ALREADY carrying a
 * payload (the velo_nat_park_t kind, a small enum in 0..5) before this slice,
 * so the has-timeout bit is packed ABOVE that payload's bits rather than
 * sharing bit 0 with it: bits 0-7 are the kind, bit 8 is has-timeout. The kind
 * never exceeds a handful of values, so 8 bits is comfortable headroom. */
#define VELO_TLS_STEP_HAS_TIMEOUT_BIT 0x100u
/* Bit 9: the declaration bound to this READ/WRITE row is the
 * byte-typed twin (`read_tls_bytes`/`write_tls_bytes`, decided from the
 * declared ok-half / data type, never from the name). Message-only, exactly
 * as VELO_SOCK_READ_IS_BYTES_BIT is: the step and the minted object are the
 * same either way. */
#define VELO_TLS_STEP_IS_BYTES_BIT 0x200u
#define VELO_TLS_STEP_ARG(kind, has_timeout, is_bytes)                         \
    ((int32_t)(((uint32_t)(kind) & 0xFFu) |                                    \
               ((has_timeout) ? VELO_TLS_STEP_HAS_TIMEOUT_BIT : 0u) |          \
               ((is_bytes) ? VELO_TLS_STEP_IS_BYTES_BIT : 0u)))
#define VELO_TLS_STEP_KIND(arg) ((int)((uint32_t)(arg) & 0xFFu))
#define VELO_TLS_STEP_HAS_TIMEOUT(arg)                                         \
    (((uint32_t)(arg) & VELO_TLS_STEP_HAS_TIMEOUT_BIT) != 0u)
#define VELO_TLS_STEP_IS_BYTES(arg)                                            \
    (((uint32_t)(arg) & VELO_TLS_STEP_IS_BYTES_BIT) != 0u)
/* Bit 10, OR-ed onto VELO_TLS_STEP_ARG: the timeout operand may be None, as
 * VELO_SOCK_READ_MAY_BE_NONE_BIT (velo/lang/io_timeout.h). */
#define VELO_TLS_STEP_MAY_BE_NONE_BIT 0x400u
#define VELO_TLS_STEP_MAY_BE_NONE(arg)                                         \
    (((uint32_t)(arg) & VELO_TLS_STEP_MAY_BE_NONE_BIT) != 0u)

/* VELO_OP_COW_LOCAL packs the local slot (low 16 bits) with an offset (high 16
 * bits) into the chunk's print_types table, so the VM privatises the local's
 * foreign compound driven by its full static TYPE (the owner test's kind AND
 * the deep copy's element-typed recursion) without reading the runtime tag
 * (de-box D). Both fit 16 bits (locals and per-chunk types are far under 64K).
 * VELO_OP_COW_VALUE's whole arg is the offset. */
#define VELO_COW_LOCAL_ARG(slot, off)                                          \
    ((int32_t)(((uint32_t)(off) << 16) | ((uint32_t)(slot) & 0xFFFFu)))
#define VELO_COW_LOCAL_SLOT(arg) ((int32_t)((uint32_t)(arg) & 0xFFFFu))
#define VELO_COW_LOCAL_OFFSET(arg)                                             \
    ((int32_t)(((uint32_t)(arg) >> 16) & 0xFFFFu))

/* VELO_OP_GEN_FREE's operand: the exit edge's
 * velo_gen_trace_why_t (the low byte) plus VELO_GEN_FREE_CLOSE when the exit
 * plan puts a GEN_CLOSE before the GEN_FREE -- the abandoned instance runs
 * the defers and errdefers armed at its resume point (its chunk's
 * cancel_heads keyed on the GEN_YIELD's resume pc) before it is freed. */
#define VELO_GEN_FREE_CLOSE 0x100
#define VELO_GEN_FREE_WHY(arg) ((int32_t)((uint32_t)(arg) & 0xFFu))

/* VELO_OP_PRINT packs its argument count (low 8 bits; a print's arity is small)
 * with an offset (the upper bits) into the chunk's print_types table, so the VM
 * renders each argument by its static type instead of the runtime tag (de-box
 * D). Reads chunk->print_types[offset .. offset+argc]. VELO_PRINT_FLUSH (bit 8)
 * says a `flush=` bool sits on the stack above the target. */
#define VELO_PRINT_FLUSH 0x100u
#define VELO_PRINT_ARG(offset, argc, flush)                                    \
    ((int32_t)(((uint32_t)(offset) << 9) | ((flush) ? VELO_PRINT_FLUSH : 0u) | \
               ((uint32_t)(argc) & 0xFFu)))
#define VELO_PRINT_ARGC(arg) ((int32_t)((uint32_t)(arg) & 0xFFu))
#define VELO_PRINT_HAS_FLUSH(arg) (((uint32_t)(arg) & VELO_PRINT_FLUSH) != 0)
#define VELO_PRINT_OFFSET(arg) ((int32_t)((uint32_t)(arg) >> 9))

/* VELO_OP_SLICE packs the base's static kind (low 8 bits) with three presence
 * bits — has_start (bit 8), has_stop (bit 9), has_step (bit 10) — for
 * `base[start:stop:step]` where any of the three may be omitted. The VM pops
 * step, then stop, then start (each only if its bit is set), then the base, and
 * slices by the base kind without reading a value tag. */
#define VELO_SLICE_ARG(kind, has_start, has_stop, has_step)                    \
    ((int32_t)((uint32_t)((uint8_t)(kind)) |                                   \
               ((uint32_t)((has_start) ? 1u : 0u) << 8) |                      \
               ((uint32_t)((has_stop) ? 1u : 0u) << 9) |                       \
               ((uint32_t)((has_step) ? 1u : 0u) << 10)))
#define VELO_SLICE_KIND(arg) ((velo_lang_type_kind_t)((uint32_t)(arg) & 0xFFu))
#define VELO_SLICE_HAS_START(arg) ((int)(((uint32_t)(arg) >> 8) & 1u))
#define VELO_SLICE_HAS_STOP(arg) ((int)(((uint32_t)(arg) >> 9) & 1u))
#define VELO_SLICE_HAS_STEP(arg) ((int)(((uint32_t)(arg) >> 10) & 1u))

/* VELO_OP_CALL_NATIVE packs the argument count (bits 0..5; arity <=
 * VELO_LANG_MAX_ARGS), the registry row index (bits 6..15, so at most
 * VELO_NATIVE_INDEX_LIMIT rows) and an offset (bits 16..31) into the chunk's
 * native_arg_kinds table, so the native ctx reads each argument's static type
 * instead of the runtime tag (de-box A). Reads
 * native_arg_kinds[offset .. offset+argc]. */
#define VELO_NATIVE_INDEX_LIMIT 1024
#define VELO_NATIVE_ARG(offset, index, argc)                                   \
    ((int32_t)(((uint32_t)(offset) << 16) |                                    \
               (((uint32_t)(index) & 0x3FFu) << 6) |                           \
               ((uint32_t)(argc) & 0x3Fu)))
#define VELO_NATIVE_ARGC(arg) ((int)((uint32_t)(arg) & 0x3Fu))
#define VELO_NATIVE_INDEX(arg) ((int)(((uint32_t)(arg) >> 6) & 0x3FFu))
#define VELO_NATIVE_OFFSET(arg) ((size_t)((uint32_t)(arg) >> 16))
_Static_assert(VELO_NATIVE_INDEX_LIMIT == 0x3FF + 1,
               "VELO_NATIVE_INDEX_LIMIT must match the 10-bit index mask");
_Static_assert(VELO_LANG_MAX_ARGS <= 0x3F,
               "VELO_OP_CALL_NATIVE packs the argument count in 6 bits");

/* VELO_OP_EXTERN_CALL packs the extern-descriptor index (bits 8..; the
 * program's externs[] table) and the argument count (low 8 bits). The
 * descriptor carries the boundary types, so no per-argument table is needed as
 * CALL_NATIVE has. */
#define VELO_EXTERN_ARG(index, argc)                                           \
    ((int32_t)(((uint32_t)(index) << 8) | ((uint32_t)(argc) & 0xFFu)))
#define VELO_EXTERN_ARGC(arg) ((int)((uint32_t)(arg) & 0xFFu))
#define VELO_EXTERN_INDEX(arg) ((int)((uint32_t)(arg) >> 8))

/**
 * @struct velo_chunk_t
 * @brief A compiled task body: instructions + constant pool + locals count.
 *
 * Zero-initialise before compiling into it; release with @ref velo_chunk_free.
 */
typedef struct velo_chunk {
    velo_instr_t *code; /**< Instruction stream. */
    size_t count;       /**< Number of instructions. */
    size_t cap;         /**< Allocated instruction slots. */

    /** Constant pool: each constant's 8-byte SLOT (slot.h's
     *  codec by `const_kinds[i]`: an int / enum / bool its integer, a float
     *  its IEEE bits, None 0). CONST copies the slot; nothing decodes it. */
    int64_t *consts;
    size_t nconsts;    /**< Number of constants. */
    size_t consts_cap; /**< Allocated constant slots. */
    /* The STATIC KIND of each constant, index-aligned with
     * `consts` and grown with it by the one `add_const`: int / float / bool /
     * None, or ENUM for an enum member's value (INT-represented; the walker
     * compares by the bare tag, so the two agree). What CONST pushes: the
     * kind walker's push, the Debug lane's stamp. Owned by the chunk. */
    velo_vm_kind_t *const_kinds;

    /* The chunk's string (and bytes) literals, each INTERNED once at compile
     * time (DEC-533-4 (a); velo_lang_string_intern): owned by
     * the chunk (program lifetime), owner NULL, never written. Every
     * evaluation of VELO_OP_MAKE_STRING pushes str_lits[arg] itself. */
    struct velo_lang_string **str_lits;
    size_t nstr_lits;
    size_t str_lits_cap;

    /* Borrowed struct-declaration AST pointers (program lifetime): MATCH_TYPE
     * compares against sdecls[arg]; the VM's native error mints (the baked
     * eu_* indices below) name their decl through it. The array is owned by
     * the chunk; the pointees are the program AST. */
    const struct velo_ast_node **sdecls;
    size_t nsdecls;
    size_t sdecls_cap;

    /* The layouts this chunk's constructor sites stamp:
     * MAKE_STRUCT[arg] mints an object of slayouts[arg], the layout the
     * compiler interned for the ctor node's recorded type -- one per
     * (decl, instantiation), so a generic `Box[int]` and `Box[str]` ctor are
     * two entries over one decl (which is why this is not sdecls). Borrowed
     * from the program's intern table (velo_lang_program_t::layouts); the
     * array is owned by the chunk. */
    const struct velo_lang_struct_layout **slayouts;
    size_t nslayouts;
    size_t slayouts_cap;

    /* Method-call descriptors (borrowed name slices, program lifetime):
     * CALL_METHOD[arg] dispatches obj.<name>(...) on the receiver's runtime
     * struct type. argc counts self plus the explicit arguments. */
    struct velo_method_call {
        const char *name;
        uint32_t name_len;
        int argc;
        /* The operand SLOTS the receiver and the arguments occupy:
         * argc plus one per cell-kinded argument (two slots each),
         * read off the method's declared signature at the call site. The
         * receiver is always one slot (a cell receiver is NARROWed to its
         * object first). What the CALL_METHOD arm pops. */
        int argslots;
    } *mcalls;
    size_t nmcalls;
    size_t mcalls_cap;

    /* Fused elementwise-chain recipes (fuse.h):
     * VELO_OP_TENSOR_FUSED_BINOP[arg] evaluates fuse_recipes[arg]. Each
     * recipe OWNS its own `steps` array (compile_fused_bind allocates one per
     * fused statement; freed alongside this pool below) — unlike sdecls/
     * mcalls, whose rows are fixed-size and inline, a recipe's step count
     * varies per statement, so the pool is an array of small owned
     * allocations rather than one flat table. */
    velo_fuse_recipe_t *fuse_recipes;
    size_t nfuse_recipes;
    size_t fuse_recipes_cap;

    /* Local-variable slots: the frame size (@c nlocals — what
     * frame_locals_alloc allocates) AND, in the same rows, the debug info a
     * debugger names them by (@ref velo_local_entry_t). ONE array rather than a
     * count beside a table, because the two could then disagree and nothing
     * would notice. Owned by the chunk; each row's @c name and @c type are
     * borrowed (the AST and the checker's type arena, both of which outlive the
     * run). */
    velo_local_entry_t *locals;
    size_t nlocals;
    size_t locals_cap;

    /* The static type each REUSED row was last bound at: a row
     * is one slot per kind CLASS, so `v = Circle(1); v = "s"; v = Sq(2)`
     * rebinds the struct row at another type while @c locals[row].type keeps
     * the first binding's. One entry per reuse that changes the row's type
     * (borrowed types, checker arena), in ascending @c pc: the chunk position
     * the binding was defined at, <= its STORE. The debugger reads the latest
     * entry of a row at or before the row's latest STORE
     * (velo_lang_debug_local_type). Empty for a program that never retypes. */
    struct velo_bind_type {
        uint32_t row;
        uint32_t pc;
        const struct velo_lang_type *type;
    } *bind_types;
    size_t nbind_types;
    size_t bind_types_cap;

    /* Scope-mark slots: one per static loop-nesting depth that
     * holds a rewinding loop (the highest such depth + 1; 0 = none). The VM
     * carves them out of the locals arena beside the frame's locals
     * (velo/lang/scope_mark.h's slot table), so a frame's slots die with it. */
    size_t nscope_slots;

    /* The task's statically-checked return SLOT kind, captured at compile
     * time from the task decl's rtype (velo_lang_slot_kind_of_type: an
     * `@extern` handle is VELO_LT_HANDLE). Lets the task-result
     * boundary decide from the STATIC type, not the runtime value tag (de-box
     * Phase 4). */
    velo_lang_type_kind_t ret_kind;
    /* Whether the return value is a two-slot CELL: the slot
     * codec's answer for ret_type's kind (velo_lang_slot_is_cell), false for
     * a generator (its RETURN leaves no value). Read by the implicit return
     * (HALT, a body that falls off its end) to push the caller a None of the
     * right width; an explicit `return` is RETURN or RETURN_W. */
    bool ret_wide;
    /* The operand SLOTS the parameters occupy: nparam_types
     * plus one per cell-kinded parameter. What a CALL / SPAWN / GEN_MAKE
     * copies from the caller's operand stack into the callee's first locals
     * (the rows are laid out in parameter order, each at its width), and
     * what velo_chunk_param_local walks. */
    size_t param_slots;
    /* The sdecls index of the AMBIENT IoError decl, or -1: baked when this
     * chunk compiles a FALLIBLE builtin call (open), so the VM can construct
     * the error VALUE at an expected failure — the VM holds no AST to look
     * it up by name. -1 also on the program-less single-task compile (the decl
     * is synthesized during the check and lives in the program), where the
     * failure stays a fault. */
    int32_t eu_ioerror;
    /* The sdecls index of the AMBIENT ValueError decl, or -1: the same
     * bake for the fallible conversions (int(s)/float(s)). */
    int32_t eu_valueerror;
    /* The sdecls index of the AMBIENT TimeoutError decl, or -1: the same
     * bake for a timed recv (VELO_OP_CHAN_RECV_TIMED). */
    int32_t eu_timeouterror;
    /* The sdecls index of the `TlsError` decl, or -1: the same bake for
     * VELO_OP_TLS_STEP. NOT an ambient decl, unlike the ones
     * above -- `TlsError` is an ordinary `error struct` declared by
     * `stdlib/tls.velo`, so it exists only in a program that imports `tls`,
     * and the parking rows' own `@native` declarations are what name it. The
     * bake is still needed for the same reason theirs is: the VM holds no AST
     * to look a struct up by name. */
    int32_t eu_tlserror;

    /* The task's full return type, borrowed from the checker's type arena (kept
     * alive across the run, like print_types below); never NULL (the compiler
     * requires recorded types). Threaded into the spawned-child
     * result deep-copy so it copies the returned compound by its static type
     * (element types and all) rather than the runtime tag. */
    const struct velo_lang_type *ret_type;

    /* The task's parameter static types (one per param, index-aligned with the
     * first `nparam_types` locals), borrowed from the checker's type arena and
     * kept alive across the run like ret_type. Threaded into VELO_OP_SPAWN so a
     * by-reference argument is deep-copied into the CHILD's pools by its static
     * type — a SNAPSHOT taken at the spawn call, so a later parent mutation of
     * the arg stays private (call-by-value) and cannot race the child. The
     * array is owned by the chunk; the pointees are borrowed. Every entry is
     * recorded. */
    const struct velo_lang_type **param_types;
    size_t nparam_types;
    /* True for a GENERATOR chunk -- flat, module-dotted AND a struct method
     * (methods are the YIELD form too, since lazy generators 3b)
     * -- whose code suspends at VELO_OP_GEN_YIELD; only GEN_NEXT/GEN_COLLECT,
     * OP_CALL_METHOD's runtime collect branch (a dynamically resolved
     * method) or a spawn boundary's collect harness may drive it. False for
     * every other chunk. */
    bool is_generator;
    /* The checker's TASK_DECL rx_params (VELO_AST_RX_MAX_PARAMS bits): bit k
     * when a spawn of this chunk counts the child as a live receiver of its
     * k-th argument (a request channel) until the child ends (VELO_OP_SPAWN). 0
     * for every other chunk. */
    uint32_t rx_params;
    /* A generator's yield element kind (`-> yields T`'s T, by the list slot
     * rule): what GEN_COLLECT, OP_CALL_METHOD's runtime
     * collect branch and a spawned generator child's accumulator stamp the
     * collected list with. VELO_LT_ANY on every other chunk. */
    velo_lang_type_kind_t gen_elem_kind;
    /* A generator's backend-neutral --trace-gen name (the
     * gen plan's NAME row, velo_lang_gen_plan_decl_name), owned by the
     * chunk; NULL on every other
     * chunk. */
    char *gen_trace_name;
    /* A generator whose abandoned instance runs code (*
     * velo_lang_gen_owes_close): a closing instance closes a child instance of
     * this chunk before it frees it. Its own close landings (one per GEN_YIELD
     * with a defer armed, after HALT) are keyed in cancel_heads on the yields'
     * resume pcs. False on every other chunk. */
    bool gen_owes_close;
    /* The body's long-lived stores keep into a region made per call (the
     * exit plan's ll_per_call): a frame of it copies into the VM's per-call
     * pool and adopts what it kept when it leaves, when ll_call_borrows
     * holds. False on every other chunk. */
    bool ll_per_call;
    /* The body's DESTINATION parameters (the exit plan's ll_dest_params, bit
     * i for parameter i): each has a hidden INT local, consecutive from
     * @c ll_dest_base in bit order, holding the region its call named (0:
     * none, the frame's own; k + 1: frame k's, vm_frame_ll_dest_pool).
     * 0 on every other chunk. */
    uint16_t ll_dests;
    uint32_t ll_dest_base;
    /* A GENERATOR's FRAME layout (docs/generators-design.md
     * §4.6): one field per local row of this chunk (a cell row and its HI
     * twin one 16-byte field), interned in the program's layout table once
     * the body is compiled (velo_lang_frame_layouts_intern) and borrowed
     * here -- what an instance's record (vm.c velo_lang_gen_t) holds, its
     * `size` this chunk's nlocals slots. NULL on every other chunk, and on a
     * generator compiled without a program (no layout table). */
    const struct velo_lang_struct_layout *gen_frame_layout;

    /* Borrowed static types of print() arguments (pointers into the checker's
     * type arena, which velo_lang_run_vm keeps alive across the run), so
     * OP_PRINT renders each argument by its type, not the runtime tag (de-box
     * D). OP_PRINT's arg packs (offset, argc); the VM reads
     * print_types[offset .. offset+argc]. A NULL entry (unchecked arg) -> the
     * tag fallback. The array is owned by the chunk; the pointees are borrowed.
     */
    const struct velo_lang_type **print_types;
    size_t nprint_types;
    size_t print_types_cap;
    /* The render DESCRIPTOR of each print_types entry (velo/lang/render.h):
     * the type's render-relevant projection, built once at compile time
     * (store_print_type) so OP_PRINT hands THE walker a descriptor tree rather
     * than a type. Parallel to print_types (the same offsets); NULL where the
     * type is NULL. The array is owned; the descriptors live in @c
     * render_descs. Forward-declared (render.h is the walker, a heavy
     * static-inline header the chunk's readers do not need; vm.c / compiler.c
     * include it themselves). */
    const struct velo_lang_render_desc **print_descs;
    velo_arena_t render_descs; /**< Owns every descriptor node of this chunk
                                  (zeroed = not yet initialised). */
    /* The EQUALITY descriptor of each container `==`/`!=`:
     * VELO_OP_EQ_VALUE's arg packs an offset into it (VELO_EQ_VALUE_ARG),
     * and value_equal (vm.c) walks that descriptor -- render.h's shape,
     * every generic `[T]` level resolved (compiler.c's eq_desc_of) --
     * instead of the operands' value tags. Its own table, NOT print_types,
     * so an `==` inside a print() argument cannot split the argument run
     * OP_PRINT reads. The array is owned; the nodes live in
     * @c render_descs. */
    const struct velo_lang_render_desc **eq_descs;
    size_t neq_descs;
    size_t eq_descs_cap;

    /* Static type kind of each native-call argument, baked at compile time so
     * OP_CALL_NATIVE's ctx reads argument types without the runtime tag (de-box
     * A). CALL_NATIVE's arg packs an offset; the VM points the native ctx's
     * arg_kinds at native_arg_kinds[offset .. offset+argc]. Owned by the chunk
     * (kinds are copied, not borrowed, unlike print_types). VELO_LT_ANY entries
     * (an unchecked / node-less arg) fall back to the tag. */
    velo_lang_type_kind_t *native_arg_kinds;
    size_t nnative_arg_kinds;
    size_t native_arg_kinds_cap;

    /* The interned per-position kind descriptors of this chunk's
     * HETEROGENEOUS tuple literals: MAKE_TUPLE's arg packs an
     * (offset, arity) into it (VELO_TUPLE_ARG), and the tuple it builds
     * BORROWS tuple_kinds + offset as its velo_lang_list::kinds -- so the
     * array is never reallocated after the chunk compiles and lives as long
     * as the program, which outlives every value a run makes. Identical
     * descriptors share one run. Owned by the chunk. */
    velo_lang_type_kind_t *tuple_kinds;
    size_t ntuple_kinds;
    size_t tuple_kinds_cap;

    /* Source positions, ascending by `at` and appended only where the position
     * changes (T2b). Read ONLY on the fault path — @ref velo_chunk_position —
     * so a run that never faults never touches it. Owned by the chunk; each
     * row's `path` is borrowed (see @ref velo_pos_entry_t). */
    velo_pos_entry_t *positions;
    size_t npositions;
    size_t positions_cap;
    /* A prelude body's chunk (velo_lang_fault_plan_t.frameless): its
     * positions serve the debugger, but a fault report skips the frame and
     * names its nearest non-frameless caller (vm.c's done:). */
    bool frameless;
    /* The body can suspend where the NATIVE backend suspends (waits.h,
     * VELO_LANG_WAIT_MODE_NATIVE: the VM's stand-in for native's async
     * classification), so native runs a plain call of it as a child future
     * and cuts its fault line like a child's; vm.c's done: cuts it the same
     * (faultmsg.h). */
    bool native_waits;
    /* An ll_per_call frame of this chunk that no call named a region for
     * needs one of its own (the exit plan's ll_call_borrows); when false,
     * what it keeps goes straight into the task's string pool, where its
     * region would be adopted anyway (vm_frame_ll_pool). */
    bool ll_call_borrows;

    /* One row per SPAWN op (@ref velo_lang_spawn_site_t), ascending by `at`:
     * read once per spawn (@ref velo_chunk_spawn_site). Owned by the chunk. */
    velo_lang_spawn_site_t *spawn_sites;
    size_t nspawn_sites;
    size_t spawn_sites_cap;

    /* The CANCEL-HEAD table (@ref velo_cancel_head_t): read
     * ONLY when a task is cancelled while suspended in this chunk, so an
     * uncancelled run never touches it. NULL/0 for a body with no `defer`.
     * Owned by the chunk. */
    velo_cancel_head_t *cancel_heads;
    size_t ncancel_heads;
    /* The FAULT-HEAD table (docs/defer-on-cancel-design.md §10): rows
     * ascend by @c resume_pc, each the FIRST pc of a range in which a
     * built-in fault runs the chain from @c landing_pc (or nothing, at
     * VELO_CANCEL_HEAD_END) before the task fails. Read only on a fault.
     * NULL/0 for a body with no `defer`. Owned by the chunk. */
    velo_cancel_head_t *fault_heads;
    size_t nfault_heads;

    /* The RESULT-KIND side table (@ref velo_rkind_entry_t):
     * sparse, ascending by `at`, read only by the Debug kind walker. Owned
     * by the chunk. */
    velo_rkind_entry_t *rkinds;
    size_t nrkinds;
    size_t rkinds_cap;

    /* THE SHADOW-KIND LANE (docs/vm-debox-design.md §R7,
     * DEC-72-S4-1): the kind walker's per-pc OPERAND-STACK MAP. Row pc is
     * `kind_map_width` bytes at `kind_map + pc * kind_map_width`: byte 0 is
     * the abstract depth of the frame's operand span at that pc
     * (VELO_VM_KIND_MAP_UNREACHED for a pc the walk never reached), bytes
     * 1.. the slot kinds, bottom first. The dispatch loop's top compares the
     * live span against it before every instruction in a Debug build
     * (vm_kinds_lane_check); a Release build leaves it NULL and never reads
     * it. Written by velo_lang_vm_kinds_verify, owned by the chunk. */
    uint8_t *kind_map;
    uint32_t kind_map_width;

    /* THE FRAME'S OPERAND DEPTH, in slots, written by the same walk in
     * every build: the deepest span any path through the body reaches
     * (@c max_depth), and the deepest a cancel / fault landing reaches above
     * the span its park or fault left (@c landing_depth, 0 without
     * landings). The VM reserves a frame's whole depth when the frame is
     * entered -- a call, already a fault position -- so no instruction in
     * the body grows the operand stack (vm_scope.inc vm_frame_need). */
    uint32_t max_depth;
    uint32_t landing_depth;
} velo_chunk_t;

/** The depth byte of a @c kind_map row the walk never reached. */
#define VELO_VM_KIND_MAP_UNREACHED 0xFFu
/** The depth byte of a @c kind_map row in the LANDING region (the cancel /
 *  close landings after the body's HALT): a landing runs on whatever span
 *  its park left, which the frame discards after the chain, so the walker
 *  models it at a RELATIVE depth and the lane checks only its locals. */
#define VELO_VM_KIND_MAP_LANDING 0xFEu
/** The depth byte of a @c kind_map row at a two-shape GUARD: a
 *  GEN_JUMP_IF_FAILED (a lazy loop's exhaustion / break edge and its failed
 *  edge with the error value on top meet there, vm_ops_gen.inc) or the
 *  JUMP_IF_FALSE_BOOL after a CHAN_FOR_NEXT (its delivered edge leaves
 *  [chan, elem, flag], its closed edge [flag]). The guard reads only the
 *  flag the walk fixed, and the walk proves both continuations; the lane
 *  checks only its locals there. */
#define VELO_VM_KIND_MAP_GUARD 0xFDu

/**
 * @brief The result-kind row of @p chunk's instruction @p at, into @p out.
 * false when no row names @p at -- the opcode fixes
 *        its own pushed kind, or the chunk was compiled by something other
 *        than compiler.c.
 */
bool velo_chunk_rkind(const velo_chunk_t *chunk, size_t at,
                      velo_vm_kind_t *out);

/**
 * @brief The whole result-kind row of @p chunk's instruction @p at (NULL
 *        when none names it): @ref velo_chunk_rkind plus the row's view.
 */
const velo_rkind_entry_t *velo_chunk_rkind_row(const velo_chunk_t *chunk,
                                               size_t at);

/**
 * @brief The local-row index of parameter @p i of @p chunk:
 *        the parameters are the first rows in declaration order, each a
 *        cell-kinded one two rows wide (its HI twin), so parameter i's row
 *        is not i. Walks the rows; a caller binding every parameter walks
 *        once with its own cursor instead. @p i past the last parameter is
 *        the slot after it (the bound every walk ends at).
 */
size_t velo_chunk_param_local(const velo_chunk_t *chunk, size_t i);

/**
 * @brief Releases a chunk's instruction and constant arrays. NULL-safe; leaves
 *        the struct zeroed.
 */
void velo_chunk_free(velo_chunk_t *chunk);

/**
 * @brief The source position of @p chunk's instruction @p at (T2b).
 *
 * Binary-searches the position side table for the last row whose `at` is <=
 * @p at. Writes @p out_line / @p out_col / @p out_path (the path may be NULL —
 * "the file being compiled"). Returns false and touches nothing when the chunk
 * carries no position for that instruction (a chunk compiled with no table, or
 * an index before the first row) — a caller must then report WITHOUT a
 * position rather than inventing one.
 *
 * Called only from the fault path.
 */
bool velo_chunk_position(const velo_chunk_t *chunk, size_t at,
                         uint32_t *out_line, uint32_t *out_col,
                         const char **out_path);

/**
 * @brief The spawn-site row of @p chunk's SPAWN instruction @p at, or NULL
 *        when the chunk recorded none for it.
 */
const velo_lang_spawn_site_t *velo_chunk_spawn_site(const velo_chunk_t *chunk,
                                                    size_t at);

#endif /* VELO_LANG_BYTECODE_H */
