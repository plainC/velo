/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file tensoraccel.c
 * @brief The tensor kernels' delegation seam — the one place that may name an
 *        accelerated library (T6-2).
 *
 * OUT OF LINE, AND THAT IS THE WHOLE POINT (DEC-T6-9(b)). The pure core stays
 * inlined in `tensorkern.h` exactly as it was; only the delegated call crosses
 * a translation-unit boundary, where a BLAS call was never going to be inlined
 * anyway. What the boundary buys is that `<cblas.h>` is needed only where velo
 * itself is built: every emitted program includes `tensorkern.h` verbatim and
 * links this object out of `libvelo_lang_rt`, so it names @ref
 * velo_tensor_accel_binop and never a library. `pathlang.c` is the precedent
 * for a compiled `.c` the emitted program links.
 *
 * ## The rule every arm here is written under
 *
 * **A BUILD OPTION MUST NEVER CHANGE A PROGRAM'S ANSWER.** `VELO_ARCH_POPCNT`
 * is the tree's precedent — change the instruction, never the number — and T5
 * made it sharper by putting the ACCUMULATION ORDER in the tensor kernels'
 * contract. If installing OpenBLAS silently rerouted a kernel to a
 * reassociating implementation, the same source would print different low bits
 * on two machines and the suite's own meaning would depend on the environment.
 *
 * That splits the kernels in two, and the split is now the file's structure.
 * Elementwise `+ - *` are per-element with no accumulation, so any correct
 * implementation is bit-identical and the shipped exact-value pins carry over
 * unchanged; @ref velo_tensor_accel_binop is reached by every program that
 * spells `a + b`, and answers the pure core's own bits.
 *
 * `matmul` and `sum` REDUCE, and every library kernel worth calling blocks and
 * vectorises the reduction — that IS the speedup — so no correct
 * implementation of them is bit-identical to the pure core. **T6-3 admits the
 * matmul half under DEC-T6-2(b)/-3(b), and ONLY behind a second surface name.**
 * `a.matmul(b)` never reaches @ref velo_tensor_accel_matmul: it passes
 * `may_delegate = false` and runs the T5 kernel and nothing else, so its
 * contract, its documented accumulation order and its two exact pins are
 * untouched by this file's existence. `a.matmul_accel(b)` is the explicit act,
 * and its answer is gated by TOLERANCE rather than by equality
 * (`test_tensoraccel_cblas.c`). `sum` has no second name and no delegate; it
 * remains bit-exact-or-nothing, and CBLAS has nothing to offer it anyway
 * (`?asum` is the sum of MAGNITUDES, a different function).
 *
 * ## What CBLAS actually offers elementwise, and why it is `?axpy`
 *
 * Censused rather than assumed. CBLAS has no vector-times-vector routine at
 * all, so `MUL` has no mapping; `?scal` takes a SCALAR multiplier and is not
 * one of velo's kernels; `?dot` / `?asum` / `?nrm2` are reductions and are
 * excluded above; `relu` has no BLAS spelling. What is left is `?axpy` —
 * `y := alpha * x + y`, single-pass, elementwise, no accumulation — which
 * covers `ADD` at `alpha = 1` and `SUB` at `alpha = -1`.
 *
 * **Bit-exact, and MEASURED rather than argued.** `alpha` is exactly ±1, so
 * even an FMA kernel computes `fma(±1, x, y)`, whose product term is exact and
 * whose sum therefore rounds exactly once — the same single rounding the pure
 * core performs when it narrows at the store. (The core widens both operands
 * to binary64 first; for binary32 that is innocuous, since binary64 carries
 * more than the 2p+2 bits double rounding needs to be harmless.) Probed
 * against this box's OpenBLAS over a discriminating 400-pair set — both signed
 * zeros, denormals at both ends of the range, the normal boundary, ±max, ±Inf
 * and a NaN payload — 0 mismatches for ADD and 0 for SUB. A vendor whose
 * `?axpy` is NOT bit-exact (one that flushes denormals, say) is caught by the
 * `tensor_accel_bit_exact` gate, which runs wherever the library is present
 * and fails loudly rather than skipping.
 *
 * **And it is worth real time, which the census did not expect.** The
 * out-of-place kernel needs a copy before the in-place `?axpy`, so the
 * delegate moves 5n bytes where the pure loop moves 3n — on traffic alone it
 * should LOSE. It wins by 11.5x anyway (MEASURED, F32, n = 4e6 x 50 reps:
 * pure core 0.344 s, `memcpy` + `cblas_saxpy` 0.030 s; 0.032 s vs 0.0017 s at
 * n = 1e5), because the pure core is not a plain loop: every element goes
 * through `velo_dtype_load_f64`'s `memcpy` pun and a per-element guard test,
 * which defeats vectorisation. The same 11.5x holds in the NATIVE shape, where
 * the emitter hands the kernel a compile-time dtype constant and the switch
 * folds — so this is not a VM-only artefact. The numbers are recorded here
 * because they are the reason the arm ships enabled; the honest measurement
 * pass is T6-4 and no gate reads them.
 */

#include "velo/lang/tensoraccel.h"

#include <limits.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/dtype.h" /* VELO_DTYPE_F32 / _F64, velo_dtype_size */
#include "velo/lang/trap.h"  /* velo_lang_trap_numeric_enabled */

#if defined(VELO_LANG_HAVE_CBLAS)
#if defined(VELO_LANG_CBLAS_ACCELERATE)
/* Accelerate's cblas.h is deprecated since macOS 13.3; the same calls come
 * from its current interface (32-bit indices, as here). */
#define ACCELERATE_NEW_LAPACK 1
#include <Accelerate/Accelerate.h>
#else
#include <cblas.h>
#endif

#if defined(__linux__) && defined(__GLIBC__)
#include <stdlib.h> /* getenv, setenv */
#include <unistd.h> /* execve */

/* glibc declares this in <unistd.h> too, under the default feature-test
 * macros this project's gnu11 build already carries -- declared again here
 * so the dependency is explicit rather than incidental. */
extern char **environ;
#endif

/* THE POOL-PINNING CONSTRUCTOR (T6-4-2 / DEC-T6-4-2).
 *
 * WHY A CONSTRUCTOR, AND WHY NOT setenv() AT THE TOP OF main(). CENSUSED
 * rather than assumed: MEASURED on this box (readelf -d libopenblas.so.0
 * shows an INIT_ARRAY entry; /proc/<pid>/status on a program that links this
 * library and calls no BLAS symbol at all already shows 32 threads a few
 * milliseconds after exec), OpenBLAS reserves its whole pthread pool in ITS
 * OWN ELF constructor, sized to the machine's core count, before any code
 * this project owns has run. A `velo_tensor_accel_pin()` called from the top
 * of `main()` is provably too late -- MEASURED by moving the identical call
 * into `main()` and observing the thread count unchanged at exec+epsilon.
 *
 * A constructor DEFINED HERE does not fix that by itself, either: this file
 * becomes part of the EXECUTABLE's own object (velo itself, or a generated
 * native program), and libopenblas.so is a DT_NEEDED DEPENDENCY of that
 * executable -- the dynamic linker always finishes initialising every
 * dependency before it starts on the depending object's own constructors,
 * and that ordering does not read `__attribute__((constructor(N)))`
 * priorities at all (MEASURED: a same-executable constructor given the
 * highest legal priority still ran after a linked .so's unprioritised one,
 * on this box's ld.so). So by the time THIS constructor's body starts, the
 * pool already exists at whatever size OpenBLAS decided from the ambient
 * environment.
 *
 * PRIORITY 101 (the earliest a program may claim; 0-100 are reserved): among
 * this executable's own constructors the pin runs first, so its re-exec
 * happens before the hash and profile startup constructor (hashkey.c) reads
 * and reports VELO_HASH, VELO_HASH_SEED and VELO_PROFILE, and a malformed one
 * is reported once, by the image that runs the program, not by the discarded
 * first one.
 *
 * `openblas_set_num_threads(1)` at that point does not help either --
 * MEASURED: it makes `openblas_get_num_threads()` report 1 but leaves every
 * already-created OS thread in place, and the concurrent-invocation
 * contention this pin exists to remove (T6-4's finding) is unchanged, within
 * noise, from the fully unpinned case.
 *
 * So the only remaining lever is to stop the pool from EVER being created at
 * more than one thread, which means the environment has to say so before
 * OpenBLAS's constructor runs at all -- i.e. before THIS exec of the
 * process. A constructor that finds the variable unset therefore sets it and
 * RE-EXECS the same binary image: `execve()` discards every thread the
 * current image has already spun up (POSIX guarantees a multi-threaded
 * process's other threads do not survive `exec`) and starts over with one
 * thread, running this same constructor again -- which this time finds the
 * variable already set and returns immediately, so there is exactly one
 * re-exec, never a loop. MEASURED end to end: 8 concurrent `--emit-c`
 * invocations of an ON build went from ~300 ms (unpinned) to ~208 ms
 * (re-exec pin) against ~198 ms for an OFF build -- the wasted
 * spin-up-then-discard of the first image's pool costs a few
 * milliseconds, not the sustained per-process contention a live 31-thread
 * pool costs for its whole lifetime.
 *
 * WHY THIS FILE RATHER THAN `main.c`. `tensoraccel.o` is pulled into a link
 * only when something in that binary actually calls a delegated kernel
 * (`velo_tensor_accel_binop` / `_matmul`, declared in `tensorkern.h` and
 * called unconditionally from the pure kernels' one funnel) -- which is
 * exactly velo itself (always, since the VM's array path always compiles in)
 * and exactly the emitted native programs that use a tensor (since only
 * those include `cgarray.h`'s kernel callers). A constructor here therefore
 * reaches BOTH of DEC-T6-4-2's targets -- velo's own process and every
 * generated program's -- with no `main.c` call site and no emitted-C change:
 * a tensor-free generated program never links this object, never links
 * libopenblas, and never pays for a pool that would not otherwise exist.
 *
 * RESPECTING AN EXPLICIT SETTING, IN BOTH DIRECTIONS. `getenv() != NULL` is
 * the whole test, which is deliberately also the test for "the user set it
 * to the empty string": `OPENBLAS_NUM_THREADS=` at invocation is a variable
 * that EXISTS with no characters, distinct from an unset one, and this
 * constructor leaves it exactly as given -- what OpenBLAS itself does with
 * an empty value is a question between it and whoever set it, not this
 * seam's to answer.
 *
 * GLIBC/LINUX ONLY, and BOTH terms are load-bearing. `/proc/self/exe` has no
 * portable equivalent, and the `(argc, argv, envp)` constructor signature is
 * a GLIBC extension: musl's crt1 calls `.init_array` entries with NO
 * arguments, so on a musl Linux this function would read argv out of
 * whatever the registers happen to hold -- undefined, and an execve() with a
 * garbage argv is a crash at best. Hence `__GLIBC__` in the guard, not just
 * `__linux__`: a musl or non-Linux ON build (this option's `find_library` is
 * not itself platform-gated) stays UNPINNED -- a recorded gap rather than a
 * silent one; see `docs/tensor-design.md`'s T6-4-2 note. Nothing about the
 * delegate's correctness depends on this: an unpinned build still answers
 * identically, it simply keeps paying the concurrent-startup cost this pin
 * exists to remove.
 */
#if defined(__linux__) && defined(__GLIBC__)
__attribute__((constructor(101))) static void
velo_tensor_accel_pin_thread_pool(int argc, char **argv, char **envp)
{
    (void)argc;
    (void)envp; /* superseded by `environ`, which setenv() may reallocate --
                 * see below. */
    if (getenv("OPENBLAS_NUM_THREADS") != NULL) {
        return; /* explicit, in either direction -- left alone. */
    }
    setenv("OPENBLAS_NUM_THREADS", "1", 1);
    /* `environ`, NOT the `envp` this constructor was handed: glibc's
     * setenv() may reallocate the environment array to grow it, and passing
     * the STALE pointer captured at this call's own entry would hand the
     * child the pre-setenv() environment -- which still lacks the variable,
     * so this same arm would fire again in the child, forever. MEASURED:
     * exactly this bug, as an infinite re-exec loop. */
    execve("/proc/self/exe", argv, environ);
    /* execve() failed -- an unusual sandbox with no /proc, say. Fall through
     * UNPINNED rather than abort: this constructor must never be the reason
     * a program fails to start, and an unpinned ON build is exactly today's
     * (pre-T6-4-2) behaviour. */
}
#endif /* __linux__ && __GLIBC__ */
#endif

/* ------------------------------------------------------------------------ */
/* THE TEST HOOK (DEC-T6-10(b)) — see tensoraccel.h for why it exists.       */
/* ------------------------------------------------------------------------ */

#if defined(VELO_TENSOR_ACCEL_TEST_HOOK)
/* Not atomic and not thread-local on purpose: the hook is compiled into ONE
 * translation unit, in ONE test binary, and is set and cleared on that test's
 * own thread between cases. Making it atomic would suggest a concurrency
 * contract this seam does not have and nothing needs. */
static velo_tensor_accel_binop_fn_t *g_test_delegate;
static velo_tensor_accel_matmul_fn_t *g_test_matmul_delegate;

void
velo_tensor_accel_set_test_delegate(velo_tensor_accel_binop_fn_t *fn)
{
    g_test_delegate = fn;
}

void
velo_tensor_accel_set_test_matmul_delegate(velo_tensor_accel_matmul_fn_t *fn)
{
    g_test_matmul_delegate = fn;
}
#endif

/* ------------------------------------------------------------------------ */
/* THE CBLAS ARM.                                                            */
/* ------------------------------------------------------------------------ */

#if defined(VELO_LANG_HAVE_CBLAS)

/* The base of @p t's first logical element, or NULL when the bytes are not
 * aligned for @p want.
 *
 * BOTH ALLOCATORS HAND BACK A VELO_ARRAY_ALIGN-ALIGNED BLOCK (array.c's carve,
 * cgarray.h's velo_cgalloc_aligned), and an element offset scales by the
 * element size, so this test passes for every ref either backend can build.
 * It is written anyway because `dtype.h`'s accessors promise the opposite —
 * "a storage block is byte-addressed and carries no alignment promise", which
 * is why they pun through `memcpy` — and a delegate that hands a misaligned
 * pointer to a vendor's SIMD kernel does not get a wrong answer, it gets a
 * fault. Refusing is total; assuming is a crash somebody else has to
 * reproduce. */
static void *
accel_base(const velo_tensor_ref_t *t, size_t want)
{
    unsigned char *p = t->data + (size_t)t->off * want;
    if (((uintptr_t)p % want) != 0) {
        return NULL;
    }
    return (void *)p;
}

static velo_tensor_accel_t
accel_cblas_binop(velo_tensor_op_t op, const velo_tensor_ref_t *out,
                  const velo_tensor_ref_t *a, const velo_tensor_ref_t *b)
{
    int64_t n;
    size_t sz;
    void *po;
    const void *pa;
    const void *pb;
    /* No vector-times-vector routine exists, so MUL is not a mapping this arm
     * declines for a numerical reason — CBLAS simply has no such call. */
    if (op != VELO_TENSOR_OP_ADD && op != VELO_TENSOR_OP_SUB) {
        return VELO_TENSOR_ACCEL_MISS;
    }
    /* `?axpy` walks ONE flat run per operand, which describes a view only when
     * it is contiguous — `velo_cgtensor_flat`'s precondition, for the same
     * reason. A strided ref goes to the pure core, which handles any layout.
     * (An `incX` of the ref's stride would serve a 1-D view, but a rank-2
     * transpose has no single increment, so one rule covers every rank.) */
    if (!velo_tensor_ref_contiguous(out) || !velo_tensor_ref_contiguous(a) ||
        !velo_tensor_ref_contiguous(b)) {
        return VELO_TENSOR_ACCEL_MISS;
    }
    /* F32 and F64 only. The narrower float formats are not a CBLAS type at
     * all, and the integer kernels wrap through velo_lang_iadd/_imul, whose
     * rule no BLAS knows. `velo_tensor_ref_stretch` (the caller's own
     * agreement step) has already proved all three dtypes
     * equal, so testing `out` tests the set. */
    if (out->dtype != VELO_DTYPE_F32 && out->dtype != VELO_DTYPE_F64) {
        return VELO_TENSOR_ACCEL_MISS;
    }
#if defined(VELO_LANG_CBLAS_ACCELERATE)
    /* Accelerate's cblas_daxpy turns a NaN's payload into the default NaN
     * (its saxpy keeps it), so F64 would not be bit-exact: the pure core. */
    if (out->dtype == VELO_DTYPE_F64) {
        return VELO_TENSOR_ACCEL_MISS;
    }
#endif
    n = velo_tensor_elems(out->shape, out->ndim);
    /* CBLAS counts in `int`. A block that big cannot be allocated today
     * (VELO_ARRAY_MAX_LEN is far below it), so this is a total-posture bound
     * rather than a reachable one — but a silently truncated length would be a
     * partially-written block, which is the worst answer available. */
    if (n <= 0 || n > (int64_t)INT_MAX) {
        return VELO_TENSOR_ACCEL_MISS;
    }
    /* The copy below assumes `out` overlaps neither operand. Both backends
     * mint a FRESH block for a kernel result, so no caller can violate it —
     * refused rather than asserted because the cost is one comparison and the
     * failure mode is a silently wrong answer, not a crash. Same-block is the
     * test, not byte ranges: two views of one block can overlap at any offset,
     * and there is no case worth admitting on the other side of that line. */
    if (out->data == a->data || out->data == b->data) {
        return VELO_TENSOR_ACCEL_MISS;
    }
    sz = velo_dtype_size(out->dtype);
    po = accel_base(out, sz);
    pa = accel_base(a, sz);
    pb = accel_base(b, sz);
    if (po == NULL || pa == NULL || pb == NULL) {
        return VELO_TENSOR_ACCEL_MISS;
    }
    /* `out = a - b` is `copy a, then axpy(-1, b)`; `out = a + b` is `copy b,
     * then axpy(+1, a)`. Either order works for ADD; b is copied so that the
     * two arms differ only in the multiplier and the copied operand, which is
     * what makes the SUB case as evidently exact as the ADD one. */
    if (op == VELO_TENSOR_OP_ADD) {
        memcpy(po, pb, (size_t)n * sz);
        if (out->dtype == VELO_DTYPE_F32) {
            cblas_saxpy((int)n, 1.0f, (const float *)pa, 1, (float *)po, 1);
        } else {
            cblas_daxpy((int)n, 1.0, (const double *)pa, 1, (double *)po, 1);
        }
    } else {
        memcpy(po, pa, (size_t)n * sz);
        if (out->dtype == VELO_DTYPE_F32) {
            cblas_saxpy((int)n, -1.0f, (const float *)pb, 1, (float *)po, 1);
        } else {
            cblas_daxpy((int)n, -1.0, (const double *)pb, 1, (double *)po, 1);
        }
    }
    return VELO_TENSOR_ACCEL_HIT;
}

/* Is @p t a rank-2 ROW-MAJOR ref with a leading dimension — the one layout
 * family `?gemm` describes? @p ld receives that leading dimension.
 *
 * `?gemm` takes an `lda` and assumes `A[i][j]` is at `i * lda + j`, so the
 * test is exactly "the last axis steps by one, and the first axis steps by at
 * least the row width". That is broader than contiguity on purpose: a
 * `t.slice[lo, hi]()` view of axis 0 has a stride[0] equal to the full row
 * width and IS describable, and it is the shape a program that tiles a matrix
 * actually produces. A TRANSPOSED view is not admitted — `CblasTrans` would
 * serve it, but the transpose flag is per-operand and interacts with the
 * `out` ref, which has no flag at all; it is recorded as available rather than
 * built, since a program can write `b.transpose()` and get a fresh contiguous
 * block through the pure copy path. */
static bool
accel_gemm_ld(const velo_tensor_ref_t *t, int64_t *ld)
{
    if (t->ndim != 2 || t->strides[1] != 1 || t->strides[0] < t->shape[1] ||
        t->strides[0] > (int64_t)INT_MAX) {
        return false;
    }
    *ld = t->strides[0];
    return true;
}

/* `out = a @ b` through `?gemm`, at `alpha = 1, beta = 0`.
 *
 * THE ONE THING THIS ARM DOES NOT PROMISE is the pure core's bits, and that is
 * the slice: a blocked, vectorised, possibly multi-threaded GEMM accumulates
 * in an order nobody specifies, so its answer differs from the `k = 0 … K-1`
 * order in the low bits. It is reached only from `a.matmul_accel(b)`
 * (DEC-T6-2(b)), which is the program saying so. */
static velo_tensor_accel_t
accel_cblas_matmul(const velo_tensor_ref_t *out, const velo_tensor_ref_t *a,
                   const velo_tensor_ref_t *b)
{
    int64_t m;
    int64_t n;
    int64_t k;
    int64_t lda;
    int64_t ldb;
    int64_t ldc;
    size_t sz;
    void *po;
    const void *pa;
    const void *pb;
    /* F32 and F64 only — `?gemm` has no narrower float type, and the integer
     * kernels wrap through velo_lang_iadd/_imul, whose rule no BLAS knows.
     * The caller has already proved all three dtypes equal. */
    if (out->dtype != VELO_DTYPE_F32 && out->dtype != VELO_DTYPE_F64) {
        return VELO_TENSOR_ACCEL_MISS;
    }
    m = out->shape[0];
    n = out->shape[1];
    k = a->shape[1];
    /* CBLAS counts in `int` throughout. The caller has proved the OUT shape
     * legal, but K belongs to the operands and is bounded here — and a
     * silently truncated dimension would be a partially-computed product,
     * which is worse than declining. */
    if (m <= 0 || n <= 0 || k <= 0 || m > (int64_t)INT_MAX ||
        n > (int64_t)INT_MAX || k > (int64_t)INT_MAX) {
        return VELO_TENSOR_ACCEL_MISS;
    }
    if (!accel_gemm_ld(out, &ldc) || !accel_gemm_ld(a, &lda) ||
        !accel_gemm_ld(b, &ldb)) {
        return VELO_TENSOR_ACCEL_MISS;
    }
    /* `?gemm` reads A and B while writing C; overlap is undefined behaviour in
     * the vendor's kernel, not merely a wrong answer. Both backends mint a
     * FRESH block for a kernel result so no caller can violate it, and the
     * test is same-BLOCK rather than byte ranges for the same reason the
     * elementwise arm's is: two views of one block overlap at any offset. */
    if (out->data == a->data || out->data == b->data) {
        return VELO_TENSOR_ACCEL_MISS;
    }
    sz = velo_dtype_size(out->dtype);
    po = accel_base(out, sz);
    pa = accel_base(a, sz);
    pb = accel_base(b, sz);
    if (po == NULL || pa == NULL || pb == NULL) {
        return VELO_TENSOR_ACCEL_MISS;
    }
    /* `beta = 0` means C is WRITTEN, never read — the reference BLAS spec's
     * own wording ("when beta is supplied as zero then C need not be set on
     * input"), which is what lets this run against the freshly-minted block
     * without the caller having to zero it. */
    if (out->dtype == VELO_DTYPE_F32) {
        cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasNoTrans, (int)m, (int)n,
                    (int)k, 1.0f, (const float *)pa, (int)lda,
                    (const float *)pb, (int)ldb, 0.0f, (float *)po, (int)ldc);
    } else {
        cblas_dgemm(CblasRowMajor, CblasNoTrans, CblasNoTrans, (int)m, (int)n,
                    (int)k, 1.0, (const double *)pa, (int)lda,
                    (const double *)pb, (int)ldb, 0.0, (double *)po, (int)ldc);
    }
    return VELO_TENSOR_ACCEL_HIT;
}

#endif /* VELO_LANG_HAVE_CBLAS */

/* ------------------------------------------------------------------------ */
/* THE DISPATCH — the one entry point tensorkern.h calls.                    */
/* ------------------------------------------------------------------------ */

const char *
velo_tensor_accel_arm_name(void)
{
#if defined(VELO_LANG_HAVE_CBLAS)
    return "cblas";
#else
    return "none";
#endif
}

velo_tensor_accel_t
velo_tensor_accel_binop(velo_tensor_op_t op, const velo_tensor_ref_t *out,
                        const velo_tensor_ref_t *a, const velo_tensor_ref_t *b)
{
    /* THE PRECONDITION EVERY ARM SHARES, and it is not a performance guard.
     * With the numerical guard ARMED the pure core stops at the FIRST element
     * that comes out NaN or Inf and leaves every later element unwritten —
     * that stop is the semantics `velo_cgarray_set_f64` gives a single element
     * store, generalised, and it is what lets the emitter run the unfused form
     * under an armed guard. A delegate writes a whole vector in one call and
     * cannot report which element offended, so it may not run at all here.
     * Tested BEFORE the hook so a stub cannot be written that violates it
     * either. */
    if (velo_lang_trap_numeric_enabled()) {
        return VELO_TENSOR_ACCEL_MISS;
    }
#if defined(VELO_TENSOR_ACCEL_TEST_HOOK)
    if (g_test_delegate != NULL) {
        return g_test_delegate(op, out, a, b);
    }
#endif
#if defined(VELO_LANG_HAVE_CBLAS)
    return accel_cblas_binop(op, out, a, b);
#else
    (void)op;
    (void)out;
    (void)a;
    (void)b;
    return VELO_TENSOR_ACCEL_MISS;
#endif
}

velo_tensor_accel_t
velo_tensor_accel_matmul(const velo_tensor_ref_t *out,
                         const velo_tensor_ref_t *a, const velo_tensor_ref_t *b)
{
    /* THE ARMED-GUARD PRECONDITION IS THE SAME ONE, AND IT SURVIVES THE
     * NUMERICS RULING. `matmul_accel` buys a program a different summation
     * order, not a different FAULT model: with the guard armed the pure kernel
     * stops at the first output element that comes out NaN or Inf and leaves
     * every later element unwritten, and a `?gemm` writes the whole block in
     * one call and can report neither which element offended nor that any did.
     * So an armed guard reaches no delegate here either, and the program gets
     * the positioned fault it asked for. Tested BEFORE the hook so a stub
     * cannot be written that violates it. */
    if (velo_lang_trap_numeric_enabled()) {
        return VELO_TENSOR_ACCEL_MISS;
    }
#if defined(VELO_TENSOR_ACCEL_TEST_HOOK)
    if (g_test_matmul_delegate != NULL) {
        return g_test_matmul_delegate(out, a, b);
    }
#endif
#if defined(VELO_LANG_HAVE_CBLAS)
    return accel_cblas_matmul(out, a, b);
#else
    (void)out;
    (void)a;
    (void)b;
    return VELO_TENSOR_ACCEL_MISS;
#endif
}
