/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file macros.h
 * @brief Global core utility macros and structural helper functions.
 *
 * @details This file acts as a centralized repository for lightweight,
 * project-wide, stateless utility macros (e.g., memory mapping, data-structure
 * navigation). To prevent compilation slowdowns and dependency bloat, strict
 * constraints govern what may be added to this file.
 *
 * @note 🔒 KEEP THIS HEADER LIGHT
 *       Included by everything. Only <stddef.h> and <stdint.h> allowed.
 *       No <stdio.h>, <stdlib.h>, <string.h>, <pthread.h>, etc.
 *
 * @note CRITICAL ARCHITECTURAL GUARDRAILS & CHECKPOINT CRITERIA:
 * Before adding a new macro or including a system header here, evaluate the
 * following "KEEP" criteria. If the macro fails any criteria, it MUST be split
 * into a dedicated submodule header (e.g., v_debug.h, v_math.h).
 *
 * 1. OMNIPRESENCE CRITERION (Universal Usage)
 *    - KEEP ONLY if the macro is required by >= 80% of the project's source
 *      files.
 *    - Niche, localized, or module-specific logic does not belong here.
 *
 * 2. LIGHTWEIGHT DEPENDENCY CRITERION (Freestanding Headers Only)
 *    - KEEP ONLY system header inclusions that are freestanding and type-only.
 *    - ALLOWED: <stddef.h> (offsetof, size_t),
 *               <stdint.h> (exact-width integers).
 *    - FORBIDDEN: Heavy I/O or runtime headers like <stdio.h>, <stdlib.h>,
 *                 <string.h>.
 *
 * 3. ZERO SIDE-EFFECTS CRITERION (No State or Side Effects)
 *    - KEEP ONLY pure, functional macros that expand to stateless expressions.
 *    - FORBIDDEN: Macros executing platform-specific calls or hidden
 *                 allocations.
 *
 * 4. STRICT PORTABILITY CRITERION (OS-Agnostic)
 *    - KEEP ONLY code that compiles natively across all target toolchains.
 *    - FORBIDDEN: Platform-specific headers (e.g., <windows.h>, <pthread.h>).
 */

#ifndef VELO_MACROS_H
#define VELO_MACROS_H

#include <stddef.h> /* Allowed: Provides offsetof for structural macros */
#include <stdint.h> /* Allowed: Provides exact-width integers */

/* ========================================================================== */
/* 0. PLATFORM QUALIFIERS                                                   */
/* ========================================================================== */

/**
 * @brief Thread-local storage qualifier.
 *
 * Expands to C11 `_Thread_local` on GCC/Clang (including MinGW) and to the
 * `__declspec(thread)` spelling MSVC requires. Keeps thread-local declarations
 * portable without pulling platform headers into public headers.
 */
#if defined(_MSC_VER)
#define VELO_THREAD_LOCAL __declspec(thread)
#else
#define VELO_THREAD_LOCAL _Thread_local
#endif

/* ========================================================================== */
/* 1. COMPILE TIME VALIDATION                                                */
/* ========================================================================== */

/**
 * @defgroup CompileTimeValidation Compile-Time Assertions
 * @brief Macros for enforcing architectural memory boundaries during
 * compilation.
 *
 * Thin wrappers over C11's native `_Static_assert`. They generate zero machine
 * code instructions and consume no runtime memory; the wrappers exist only to
 * keep the project's `VELO_`-prefixed spelling and the bare-token message
 * ergonomics at call sites.
 * @{
 */

/**
 * @brief Asserts a condition at the global file/header namespace scope.
 *
 * Expands to a C11 `_Static_assert`, so it is safe to use outside function
 * blocks (e.g., inside header files right after a struct definition). The
 * @p message token is stringified into the diagnostic emitted on failure.
 *
 * @note If the assertion fails, the compiler reports the failed
 * `_Static_assert` with the stringified @p message as its text.
 *
 * @param condition Expression to evaluate. Must be resolvable at compile-time
 * (e.g., `sizeof()`).
 * @param message   A single, continuous text token (no spaces, no quotes)
 * describing the error; it is stringified for the diagnostic.
 *
 * @code
 * // Aborts the build if the structure grows beyond the hardware budget:
 * VELO_STATIC_ASSERT_GLOBAL(sizeof(foo_config_t) <= 16, config_struct_bloated);
 * @endcode
 */
#define VELO_STATIC_ASSERT_GLOBAL(condition, message)                          \
    _Static_assert((condition), #message)

/**
 * @brief Asserts a condition inside a function block.
 *
 * Also expands to a C11 `_Static_assert`. The GLOBAL/LOCAL split is retained
 * for readability at call sites; both forms compile at any scope under C11.
 *
 * @param condition Expression to evaluate. Must be resolvable at compile-time.
 *
 * @code
 * void process_buffer(void *ptr) {
 *     // Enforce local algorithmic pointer alignments:
 *     VELO_STATIC_ASSERT_LOCAL(sizeof(void *) == 8);
 * }
 * @endcode
 */
#define VELO_STATIC_ASSERT_LOCAL(condition)                                    \
    _Static_assert((condition), "VELO_STATIC_ASSERT_LOCAL "                    \
                                "failed: " #condition)

/* ========================================================================== */
/* 2. MEMORY & STRUCTURE NAVIGATION                                           */
/* ========================================================================== */

/**
 * @brief Retrieves a pointer to the embedding structure from a member pointer.
 * @param ptr    Pointer to the structure member.
 * @param type   The data type of the parent/containing structure.
 * @param member The literal name of the member field within the structure.
 * @return Pointer to the base of the parent 'type' structure.
 */
#define VELO_CONTAINER_OF(ptr, type, member)                                   \
    ((type *)((char *)(ptr) - offsetof(type, member)))

/* ========================================================================== */
/* 3. TYPE HELPERS                                                            */
/* ========================================================================== */
/**
 * @brief Sets the active exception frame's code with the current file and line.
 *
 * Writes @c velo_task_exception_frame() (the running task's retained frame, or
 * the per-thread fallback) — the frame is not embedded in the task header
 * (see docs/task-storage-spec.md). Used in task code, which includes
 * @c velo/task.h (the accessor's declaration).
 *
 * @param task_ptr Accepted for source compatibility and evaluated, but no
 *                 longer names the frame.
 * @param code     Error code.
 */
#define VELO_TASK_SET_ERROR(task_ptr, code)                                    \
    do {                                                                       \
        velo_task_error_t *velo_set_error_frame_ =                             \
            velo_task_exception_frame();                                       \
        velo_set_error_frame_->error_file = __FILE__;                          \
        velo_set_error_frame_->error_line = __LINE__;                          \
        velo_set_error_frame_->error_code = (code);                            \
        (void)(task_ptr);                                                      \
    } while (0)

/* -------------------------------------------------------------------------- */
/*                              TASK ID LAYOUT                                */
/* -------------------------------------------------------------------------- */
/**
 * @defgroup task_id Task ID bit layout
 * @{
 *
 * A task's @c task_id field encodes two concerns in a single 64-bit value:
 *
 * @code
 *   [63         48][47                           0]
 *      sched_id           task_index
 * @endcode
 *
 * - **task_index** (bits 47–0): stable registry index assigned by
 *   @c velo_task_register; used as the key into @c g_velo_task_registry[].
 *   Never changes after assignment.  48 bits supports up to 281 trillion
 *   unique task identifiers.
 *
 * - **sched_id** (bits 63–48): sequential ID of the scheduler that currently
 *   owns the task.  Written by @c velo_scheduler_queue_task under the queue
 *   lock.  Only set while the task is in @c VELO_TASK_STATUS_INIT — after
 *   the task starts running this field is stable, so no atomics are needed.
 *   16 bits supports up to 65535 concurrent schedulers.
 */

/** @brief Extracts the home scheduler ID from a compound task ID. */
#define VELO_TASK_SCHED_ID(tid) ((uint32_t)(((tid) >> 48) & 0xFFFFu))

/** @brief Extracts the stable task registry index from a compound task ID. */
#define VELO_TASK_INDEX(tid) ((uint64_t)((tid) & 0x0000FFFFFFFFFFFFull))

/**
 * @brief Builds a compound task ID from a registry index and a scheduler ID.
 * @param idx     Task registry index (bits 47–0).
 * @param sched   Scheduler sequential ID (bits 63–48).
 */
#define VELO_TASK_MAKE_ID(idx, sched)                                          \
    (((uint64_t)((sched) & 0xFFFFu) << 48) |                                   \
     ((uint64_t)(idx) & 0x0000FFFFFFFFFFFFull))

/** @} */

/* ========================================================================== */
/* 4. TASK STACK, one generic stack per task                                  */
/* ========================================================================== */

/**
 * @section stack_convention Structural Naming Convention Requirements
 * To achieve type-safety with zero runtime pointer-chasing overhead, these
 * macros utilize implicit property evaluation via token compilation. Any
 * concrete task container implementing an embedded stack MUST name its fields
 * exactly as follows:
 *
 *  1. `stack_base`- Points to slot 0 of the allocated buffer.
 *  2. `stack_top` - Points to the NEXT available empty slot.
 *  3. `stack_max` - Points to the absolute upper safety boundary address.
 *
 * @note Context-Switch Exception Triggering
 * These macros contain direct 'return VELO_STATUS_ERROR;' statements. They are
 * designed exclusively for cooperative, polymorphic coroutine execution
 * routines (e.g., task->run_fn) to handle structural failures. They will
 * automatically fill the active exception frame (velo_task_exception_frame)
 * before yielding execution back to the scheduler loop. Do NOT invoke these
 * macros inside standard nested application helper functions unless you handle
 * the return value correctly.
 */
/**
 * @section single_stack_wrappers Streamlined Single-Stack API Aliases
 * Enforces the standardized prefix naming convention 'stack' implicitly.
 * Expected task layout properties: 'stack_base', 'stack_top', and 'stack_max'.
 */

/**
 * @brief Zero-overhead type-safe coroutine stack push macro.
 *
 * Checks for array boundary limits using `stack_max`. If capacity is exceeded,
 * it populates the active exception frame with VELO_ERROR_STACK_OVERFLOW and
 * exits the task scope.
 *
 * @param task_ptr Pointer to the concrete task structure.
 * @param val      The concrete struct object value to push onto the stack
 *                 buffer.
 */
#define VELO_TASK_STACK_PUSH(task_ptr, val)                                    \
    VELO_MULTI_STACK_PUSH(task_ptr, stack, val)

/**
 * @brief Zero-overhead type-safe coroutine stack pop macro.
 *
 * Safely decrements the tracking index cursor. If the stack is already empty,
 * it populates the active exception frame with VELO_ERROR_STACK_UNDERFLOW and
 * exits the task scope.
 *
 * @param task_ptr Pointer to the concrete task structure.
 */
#define VELO_TASK_STACK_POP(task_ptr) VELO_MULTI_STACK_POP(task_ptr, stack)

/**
 * @brief Clean utility macro to peek at the active top element of the stack.
 *
 * Safely extracts a pointer to the highest active element index without
 * modifying state.
 *
 * @param task_ptr Pointer to the concrete task structure.
 * @return Pointer to the top stack element frame, or NULL if the stack is
 * completely empty.
 */
#define VELO_TASK_STACK_PEEK_PTR(task_ptr, fallback_ptr)                       \
    VELO_MULTI_STACK_PEEK_PTR(task_ptr, stack, fallback_ptr)

/**
 * @brief Clean utility macro to peek the top element value of the stack.
 * @param task_ptr     Pointer to the concrete task structure.
 * @param fallback_val The value returned if the stack is completely empty.
 */
#define VELO_TASK_STACK_PEEK_VAL(task_ptr, fallback_value)                     \
    VELO_MULTI_STACK_PEEK_VAL(task_ptr, stack, fallback_value)

/**
 * @brief Evaluates whether a specific named task stack vector is empty.
 *
 * Compiles to a single pointer comparison statement. Avoids branching logic.
 *
 * @param task_ptr Pointer to the concrete task structure container.
 * @return True if the stack has no elements (top == base), false otherwise.
 */
#define VELO_TASK_STACK_IS_EMPTY(task_ptr)                                     \
    VELO_MULTI_STACK_IS_EMPTY(task_ptr, stack)

/**
 * @brief Checks whether the stack has reached its maximum allocated capacity.
 */
#define VELO_TASK_STACK_FULL(task_ptr) VELO_MULTI_STACK_FULL(task_ptr, stack)

/**
 * @brief Returns the total number of elements currently stored in the stack.
 * Uses pointer arithmetic to divide byte differences by sizeof(element_type)
 * implicitly.
 */
#define VELO_TASK_STACK_SIZE(task_ptr) VELO_MULTI_STACK_SIZE(task_ptr, stack)

/**
 * @brief Returns the absolute maximum number of elements the stack buffer can
 * hold.
 */
#define VELO_TASK_STACK_CAPACITY(task_ptr)                                     \
    VELO_MULTI_STACK_CAPACITY(task_ptr, stack)

/**
 * @brief Returns the number of empty slots remaining before a stack overflow
 *        triggers.
 *
 * Compiles down to a single pointer subtraction step.
 * Formally equivalent to: CAPACITY(task) - SIZE(task)
 *
 * @param task_ptr Pointer to the concrete task structure container.
 * @return The total number of available slots left in the stack allocation
 *         block.
 */
#define VELO_TASK_STACK_REMAINING(task_ptr)                                    \
    VELO_MULTI_STACK_REMAINING(task_ptr, stack)

/**
 * @brief Instantly clears the entire stack vector.
 * Does not wipe the underlying memory, but resets the cursor so it can be
 * overwritten.
 */
#define VELO_TASK_STACK_CLEAR(task_ptr) VELO_MULTI_STACK_CLEAR(task_ptr, stack)

/* ========================================================================== */
/* 5. TASK STACK, prefixed stack for specific type                            */
/* ========================================================================== */

/**
 * @section stack_convention Structural Naming Convention Requirements
 * To achieve type-safety with zero runtime pointer-chasing overhead, these
 * macros utilize implicit property evaluation via token compilation. Any
 * concrete task container implementing an embedded stack MUST name its fields
 * exactly as follows. The selected prefix must be given as an argument to
 * all macros.
 *
 *  1. `<prefix>_base`- Points to slot 0 of the allocated buffer.
 *  2. `<prefix>_top` - Points to the NEXT available empty slot.
 *  3. `<prefix>_max` - Points to the absolute upper safety boundary address.
 *
 * @note Context-Switch Exception Triggering
 * These macros contain direct 'return VELO_STATUS_ERROR;' statements. They are
 * designed exclusively for cooperative, polymorphic coroutine execution
 * routines (e.g., task->run_fn) to handle structural failures. They will
 * automatically fill the active exception frame (velo_task_exception_frame)
 * before yielding execution back to the scheduler loop. Do NOT invoke these
 * macros inside standard nested application helper functions unless you handle
 * the return value correctly.
 */

/**
 * @brief Zero-overhead type-safe push targeting an arbitrary named task stack
          vector.
 * @param task_ptr Pointer to the concrete task structure container.
 * @param prefix   The unique field name prefix of the target stack
 *                 (e.g., payload, state, data, string).
 * @param val      The value, primitive, or structure being pushed.
 */
#define VELO_MULTI_STACK_PUSH(task_ptr, prefix, val)                           \
    do {                                                                       \
        if ((task_ptr)->prefix##_top >= (task_ptr)->prefix##_max) {            \
            VELO_TASK_SET_ERROR(task_ptr, VELO_ERROR_STACK_OVERFLOW);          \
            return VELO_TASK_STATUS_FAILURE;                                   \
        }                                                                      \
        *((task_ptr)->prefix##_top)++ = (val);                                 \
    } while (0)

/**
 * @brief Zero-overhead type-safe coroutine stack pop macro.
 *
 * Safely decrements the tracking index cursor. If the stack is already empty,
 * it populates the active exception frame with VELO_ERROR_STACK_UNDERFLOW and
 * exits the task scope.
 *
 * @param task_ptr Pointer to the concrete task structure.
 * @param prefix   The unique field name prefix of the target stack
 *                 (e.g., payload, state, data, string).
 */
#define VELO_MULTI_STACK_POP(task_ptr, prefix)                                 \
    do {                                                                       \
        if ((task_ptr)->prefix##_top <= (task_ptr)->prefix##_base) {           \
            VELO_TASK_SET_ERROR(task_ptr, VELO_ERROR_STACK_UNDERFLOW);         \
            return VELO_TASK_STATUS_FAILURE;                                   \
        }                                                                      \
        (task_ptr)->prefix##_top--;                                            \
    } while (0)

/**
 * @brief Multi-stack peek macro returning a pointer.
 * @param task_ptr     Pointer to the concrete task structure.
 * @param prefix       The field name prefix of the target stack.
 * @param fallback_ptr The pointer value returned if the stack is completely
 *                     empty.
 */
#define VELO_MULTI_STACK_PEEK_PTR(task_ptr, prefix, fallback_ptr)              \
    (((task_ptr)->prefix##_top == (task_ptr)->prefix##_base)                   \
         ? (fallback_ptr)                                                      \
         : ((task_ptr)->prefix##_top - 1))

/**
 * @brief Multi-stack peek macro returning a value.
 * @param task_ptr     Pointer to the concrete task structure.
 * @param prefix       The field name prefix of the target stack.
 * @param fallback_val The value returned if the stack is completely empty.
 */
#define VELO_MULTI_STACK_PEEK_VAL(task_ptr, prefix, fallback_value)            \
    (((task_ptr)->prefix##_top == (task_ptr)->prefix##_base)                   \
         ? (fallback_value)                                                    \
         : *((task_ptr)->prefix##_top - 1))

/**
 * @brief Evaluates whether a specific named task stack vector is empty.
 *
 * Compiles to a single pointer comparison statement. Avoids branching logic.
 *
 * @param task_ptr Pointer to the concrete task structure container.
 * @param prefix   The unique field name prefix of the target stack
 *                 (e.g., state, data).
 * @return True if the stack has no elements (top == base), false otherwise.
 */
#define VELO_MULTI_STACK_IS_EMPTY(task_ptr, prefix)                            \
    ((task_ptr)->prefix##_top == (task_ptr)->prefix##_base)

/**
 * @brief Returns the total number of elements currently stored in the stack.
 * Uses pointer arithmetic to divide byte differences by sizeof(element_type)
 * implicitly.
 */
#define VELO_MULTI_STACK_SIZE(task_ptr, prefix)                                \
    ((size_t)((task_ptr)->prefix##_top - (task_ptr)->prefix##_base))

/**
 * @brief Checks whether the stack has reached its maximum allocated capacity.
 */
#define VELO_MULTI_STACK_FULL(task_ptr, prefix)                                \
    ((task_ptr)->prefix##_top >= (task_ptr)->prefix##_max)

/**
 * @brief Instantly clears the entire stack vector.
 * Does not wipe the underlying memory, but resets the cursor so it can be
 * overwritten.
 */
#define VELO_MULTI_STACK_CLEAR(task_ptr, prefix)                               \
    do {                                                                       \
        (task_ptr)->prefix##_top = (task_ptr)->prefix##_base;                  \
    } while (0)

/**
 * @brief Returns the absolute maximum number of elements the stack buffer can
 * hold.
 */
#define VELO_MULTI_STACK_CAPACITY(task_ptr, prefix)                            \
    ((size_t)((task_ptr)->prefix##_max - (task_ptr)->prefix##_base))

/**
 * @brief Clones the active top element and pushes it onto the stack a second
 * time. Triggers a standard stack overflow check internally.
 */
#define VELO_MULTI_STACK_DUP(task_ptr, prefix)                                 \
    do {                                                                       \
        if ((task_ptr)->prefix##_top >= (task_ptr)->prefix##_max) {            \
            VELO_TASK_SET_ERROR((task_ptr), VELO_ERROR_STACK_OVERFLOW);        \
            return VELO_TASK_STATUS_FAILURE;                                   \
        }                                                                      \
        *(task_ptr)->prefix##_top = *((task_ptr)->prefix##_top - 1);           \
        (task_ptr)->prefix##_top++;                                            \
    } while (0)

/**
 * @brief Returns the number of empty slots remaining before a stack overflow
 *        triggers.
 *
 * Compiles down to a single pointer subtraction step.
 * Formally equivalent to: CAPACITY(task) - SIZE(task)
 *
 * @param task_ptr Pointer to the concrete task structure container.
 * @param prefix   The unique field name prefix of the target stack
 * (e.g., state, data).
 * @return The total number of available slots left in the stack allocation
 *         block.
 */
#define VELO_MULTI_STACK_REMAINING(task_ptr, prefix)                           \
    ((size_t)((task_ptr)->prefix##_max - (task_ptr)->prefix##_top))

/**
 * @brief Re-expand a completed macro invocation. Portability shim, not an API.
 *
 * Used by the variadic self-description macros (@c VELO_TASK_INFO,
 * @c VELO_MODULE), which forward @c __VA_ARGS__ into an inner macro that has
 * named parameters. MSVC's LEGACY preprocessor passes @c __VA_ARGS__ on as a
 * SINGLE argument, so the inner macro's first parameter would swallow the lot
 * and the invocation would fail as "not enough arguments". Re-expanding the
 * completed invocation re-splits it. Conforming preprocessors (and MSVC under
 * @c /Zc:preprocessor) are unaffected.
 */
#define VELO_EXPAND_(x) x

/**
 * @brief Mark a return value that a caller MUST inspect.
 *
 * A compile-time guard for the API shape where ignoring the result is a
 * correctness bug rather than a style lapse — the caller has to act on what it
 * says. It exists because that class of bug is silent by construction:
 * @c velo__nursery_spawn returned @c void, so its clean rejection of a child
 * was invisible, both language backends went on to await a result that could
 * never arrive, and reaching a documented limit corrupted the heap.
 *
 * Deliberately ignoring one is fine, but a @c (void) cast will NOT do it: GCC
 * pointedly ignores that cast for this attribute (clang honours it), so the
 * portable idiom is to bind the result and discard the variable —
 * @code
 *     bool ok = VELO_NURSERY_SPAWN(...);
 *     (void)ok; // why ignoring is correct HERE
 * @endcode
 * Being made to write that sentence is the point.
 *
 * Zero weight: an attribute, no include. GNU-compatible compilers only (gcc,
 * clang, MinGW); MSVC's equivalent is @c _Check_return_, which would drag in
 * @c <sal.h> and this header admits no system headers beyond @c <stddef.h> /
 * @c <stdint.h>, so MSVC simply goes unguarded. Losing the guard on one
 * toolchain is not a portability hazard — it changes no semantics.
 */
#if defined(__GNUC__) || defined(__clang__)
#define VELO_MUST_CHECK __attribute__((warn_unused_result))
#else
#define VELO_MUST_CHECK
#endif

#endif /* VELO_MACROS_H */
