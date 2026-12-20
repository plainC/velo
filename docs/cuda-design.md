<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# CUDA hello world -- a `cuda` binding over `@extern` (gitea #426)

## Current state (2026-10-24): S0 + S1 LANDED (+ #785: `launch` / `download` answer `None ! CudaError`); DEC-CUDA-1..6 RULED (all (a)); S2 Tensor bridge is a later slice

**Ruled (user, 2026-10-12):** DEC-CUDA-1 (a) a small C helper builds
`cuLaunchKernel`'s `void **` kernel-params array, no language change;
DEC-CUDA-2 (a) CUDA driver API + NVRTC, no nvcc, the kernel SOURCE lives in
the velo program; DEC-CUDA-3 (a) home = stdlib `cuda.velo`, the sqlite3 model
(since gitea #1430 the module `gpu.cuda`, `stdlib/gpu/cuda.velo`; `import
cuda` warns until 0.2.0).
**Ruled (user, 2026-10-23, section 5):** DEC-CUDA-4 (a) an uncounted
`Array[T]` crosses `@extern` by address; DEC-CUDA-5 (a) the helper's
C-string cell, no `Out[str]`; DEC-CUDA-6 (a) configure-time skip for the
native rows, `cuInit` failure -> 77 at run time.

**Scope.** `cuda` is the LOW-LEVEL, explicit `@extern` binding (driver API +
NVRTC): it adds no language surface and no device-tagged Tensor, and nothing
moves to the GPU implicitly. Whether tensor GPU support (#209 delegated
kernels / tensor-design T6 device tags) builds ON this module or on a
delegated library is an OPEN question for a later design round, not decided
here.

**Landed, one gap per commit (section 2's list):**
- G1 (#747): a called uniform-out `@extern` lowers natively -- the wrapper
  returns the slot list the backend gives every uniform tuple; a 64-bit out
  crosses as `(void *)&tmp` (CUdeviceptr is `unsigned long long`).
- G2 + G3 (DEC-CUDA-4): VELO_EXTERN_ARRAY_PTR, any numeric rank-1 `Array[T]`
  by address, borrowed, one C slot; a strided view faults on both backends.
- G5 (#748): `sys.has_library(spec)`, velo_os_has_library over the alias table.
- G7 + G4 (DEC-CUDA-1/5): `velo/cuda_args.h` (velo_lib), plain memory: cells,
  the `void **` view, a cell as a C-string out. Plus CMake's VELO_HAVE_CUDA
  and `test_cuda_codes.c` (the mirrored enum values, against <cuda.h>).
- S1: `src/velo/lang/stdlib/gpu/cuda.velo`, `examples/cuda_hello.velo` (1M floats,
  every element EXACT), G6 (the `cuda` / `nvrtc` aliases, Linux + Windows
  names; the toolkit include row; a LIBRARY-DIRECTORY row so `--link-libs`
  prints `-L/usr/local/cuda/lib64` before `-lnvrtc` -- an existing flag, no
  new one; the three parity scripts' missing-library probe is now ONE copy in
  `tools/parity_lib_path.sh` and carries the -L), `tools/cuda_gate.sh`
  (ctest `cuda_gate`: both programs through tools/parity.sh plus ABSOLUTE
  lines, RESOURCE_LOCK `gpu` shared with the ASan/UBSan example arms), the
  NVRTC compile-error row (`tests/system/scripts/cuda_compile_error.velo`:
  the log line naming the identifier), and the no-GPU twin
  `lang_example_cuda_hello_no_gpu` (runs where CMake found no CUDA, incl.
  wine, and requires the exit-77 skip).

**Found on the way:** the VM compiled a bare `f() !` on a `None ! E` call
with the TWO-slot union left on the stack (Debug kind-walk abort, a Release
mis-pop) -- fixed in compiler.c's TRYPROP arm; `-> None ! E` did not
lower natively at all (`the return type is not a native ctype`), so the
module's `launch` / `download` answered an `int` (threads launched, elements
copied) instead -- filed and closed as gitea #785, which lowers the union with
a unit ok member; both now answer `None ! CudaError`; and
(review B1) a wrapper taking the fault latch AND the arena emitted
`velo__errvelo__arena` -- fixed, pinned by `extern_abi_array_ptr_arena`.
The gate's lifetime legs: parity-asan (native, host), the ASan VM, and
compute-sanitizer `--leak-check full` (device memory), where each exists.
A `Device` belongs to the task that opened it (its context is current on
that thread only).
**2026-11-26 (gitea #1477):** `compile` builds and loads a cubin for `sm_XY`,
not PTX (section 1), so a toolkit newer than the driver works.

**NEXT:** S2 (optional) Tensor bridge: upload/download `Tensor[F32,[N]]`,
cuBLAS behind a second surface name (DEC-T6-3); a later design (gitea
#1829). The Windows NVRTC/driver names
are unmeasured (no NVIDIA Windows box): under wine `is_available()` is False and
the row skips, which is all that is pinned there.

---

## 1. The flow

`cuInit(0)` -> `cuDeviceGet(&dev, 0)` -> compute capability (two
`cuDeviceGetAttribute`) -> `cuDevicePrimaryCtxRetain` + `cuCtxSetCurrent` ->
`nvrtcCreateProgram` / `nvrtcCompileProgram("--gpu-architecture=sm_XY")`
-> on failure `nvrtcGetProgramLogSize` + `nvrtcGetProgramLog` (the message) ->
`nvrtcGetCUBINSize` + `nvrtcGetCUBIN` -> `nvrtcDestroyProgram` ->
`cuModuleLoadData` (the cubin) -> `cuModuleGetFunction` -> `cuMemAlloc_v2` x3
-> `cuMemcpyHtoD_v2` x2 -> `cuLaunchKernel(fn, grid, block, 0, NULL,
params, NULL)` -> `cuCtxSynchronize` -> `cuMemcpyDtoH_v2` -> `cuMemFree_v2` x3
-> `cuModuleUnload` -> `cuDevicePrimaryCtxRelease`.

**A cubin, not PTX (gitea #1477).** The kernel is compiled for the device's
REAL architecture (`sm_XY`, from its compute capability; `Device.arch` keeps
the `compute_XY` spelling) and the cubin is loaded, so the driver needs no PTX
JIT. Loading PTX failed on a Windows box whose toolkit (13.5) was newer than
its newest driver (CUDA 13.3): `cuModuleLoadData` answered 222,
`CUDA_ERROR_UNSUPPORTED_PTX_VERSION`. A cubin from a newer toolkit loads on an
older driver of the same CUDA major. There is no PTX fallback: NVRTC accepts
`sm_XY` and `compute_XY` for the same list of architectures
(`nvrtcGetSupportedArchs`), so a toolkit that cannot target the device's
`sm_XY` cannot emit its `compute_XY` PTX either, and fails with
`NVRTC_ERROR_INVALID_OPTION`. Falling back to PTX for a LOWER supported
architecture is a filed follow-up. The gate pins the cubin: `cuda_gate` runs
`cuda_hello` again with `CUDA_CACHE_DISABLE=1 CUDA_DISABLE_PTX_JIT=1`, where
any PTX load fails with 223 (`CUDA_ERROR_JIT_COMPILATION_DISABLED`).

`cuMemAlloc` / `cuMemcpyHtoD` / `cuMemFree` are MACROS in `cuda.h` for the
`_v2` symbols, so `name=` must spell the `_v2` name: a macro has no symbol for
the VM's `dlsym` (the `M_PI` situation), and the C backend's direct call to
the `_v2` name is declared by the header.

## 2. The probe (velo `--quiet` and `--emit-c --why-not-native`, caged)

- `cuInit`, `cuDeviceGet` (`Out[i32]`), `cuMemAlloc_v2` (`Out[u64]`),
  `cuMemFree_v2` on the VM: all bind and run (`cuMemAlloc` answers 201,
  `CUDA_ERROR_INVALID_CONTEXT`, as it must without a context). Native:
  `decline: main@22: an '@extern' out-parameter result whose values share one
  type does not lower natively` -- G1, on the very first scalar out.
- `nvrtcCreateProgram(Out[Prog], str, str, i32, Names, Names)` +
  `nvrtcCompileProgram(Prog, i32, List[str])` + `nvrtcGetErrorString`: VM
  prints `compile 0 NVRTC_SUCCESS`; native emits, and the C compiles under
  `tools/codegen_parity.cflags` with only the usual unused-* warnings.
- `memset(a: Array[F32], ...)`: `error: parameter 'a' is not an '@extern'
  boundary type` -- G2.
- `nvrtcGetPTX(p, buf: Array[U8])`: `error: a 'List[u8]' or 'Array[U8]'
  '@extern' parameter needs array_len="..."` -- G3.
- `cuGetErrorString(rc, s: Out[str])`: `error: 'Out[T]' takes a scalar ... or
  an opaque '@extern' handle` -- G4.
- `lib="libnope.so.1"`: `runtime error: @extern: cannot open library` at the
  first call, exit 1, and `try` no longer exists (errors are values) -- G5.

## 3. The DEC-CUDA-1 helper

A velo-runtime C helper with NO CUDA dependency (it builds memory, it never
calls the driver), bound through `@extern` with no `lib=` like `tls`'s
`velo_tls_*`, so it links into every program and exports through the
Windows `.def`:

```c
velo_cuda_args_t *velo_cuda_args_create(int64_t count);   /* zeroed slots   */
void velo_cuda_args_set_u64(velo_cuda_args_t *, int64_t i, uint64_t v);
void velo_cuda_args_set_i32(velo_cuda_args_t *, int64_t i, int32_t v);
void velo_cuda_args_set_f32(velo_cuda_args_t *, int64_t i, float v);
void **velo_cuda_args_params(velo_cuda_args_t *);         /* the void ** */
void velo_cuda_args_destroy(velo_cuda_args_t *);          /* NULL-safe   */
```

Each slot is an 8-byte cell; `params[i]` points at cell `i`, which is what
`cuLaunchKernel` reads (it copies the argument values at launch, so the block
may be destroyed right after the launch returns). The same helper is where
G3/G4 can be answered without touching `@extern` if DEC-CUDA-4 picks (b): a
`velo_cuda_cstr(const char *) -> str` copy reads a `const char **` out held in
a handle cell, and a helper-owned `char` buffer receives `nvrtcGetPTX` /
`nvrtcGetProgramLog`.

## 4. The C repro (S0, compiled and run caged on the dev box)

This S0 repro loads PTX; the module now compiles `sm_XY` and loads the cubin
(`nvrtcGetCUBINSize` / `nvrtcGetCUBIN`, section 1).

```c
#include <cuda.h>
#include <nvrtc.h>
#include <stdio.h>
#include <stdlib.h>

static const char *KSRC =
    "extern \"C\" __global__ void add(const float *a, const float *b,"
    " float *c, int n)\n{ int i = blockIdx.x * blockDim.x + threadIdx.x;"
    " if (i < n) c[i] = a[i] + b[i]; }\n";

#define CK(x) do { CUresult r_ = (x); if (r_ != CUDA_SUCCESS) { \
    const char *m_ = NULL; cuGetErrorString(r_, &m_); \
    fprintf(stderr, "%s: %d %s\n", #x, (int)r_, m_ ? m_ : "?"); \
    return 1; } } while (0)

int main(void)
{
    if (cuInit(0) != CUDA_SUCCESS) return 77;          /* no GPU: skip */
    CUdevice dev; CK(cuDeviceGet(&dev, 0));
    int major = 0, minor = 0;
    CK(cuDeviceGetAttribute(&major, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR, dev));
    CK(cuDeviceGetAttribute(&minor, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR, dev));
    CUcontext ctx; CK(cuDevicePrimaryCtxRetain(&ctx, dev)); CK(cuCtxSetCurrent(ctx));
    nvrtcProgram prog;
    if (nvrtcCreateProgram(&prog, KSRC, "add.cu", 0, NULL, NULL) != NVRTC_SUCCESS) return 1;
    char arch[64]; snprintf(arch, sizeof arch, "--gpu-architecture=compute_%d%d", major, minor);
    const char *opts[] = {arch};
    nvrtcResult cr = nvrtcCompileProgram(prog, 1, opts);
    size_t logn = 0; nvrtcGetProgramLogSize(prog, &logn);
    char *log = malloc(logn); nvrtcGetProgramLog(prog, log);
    if (cr != NVRTC_SUCCESS) { fprintf(stderr, "nvrtc: %s\n%s\n", nvrtcGetErrorString(cr), log); return 1; }
    free(log);
    size_t ptxn = 0; nvrtcGetPTXSize(prog, &ptxn);
    char *ptx = malloc(ptxn); nvrtcGetPTX(prog, ptx); nvrtcDestroyProgram(&prog);
    CUmodule mod; CK(cuModuleLoadData(&mod, ptx)); free(ptx);
    CUfunction fn; CK(cuModuleGetFunction(&fn, mod, "add"));
    int n = 1 << 20; size_t bytes = (size_t)n * sizeof(float);
    float *a = malloc(bytes), *b = malloc(bytes), *c = malloc(bytes);
    for (int i = 0; i < n; i++) { a[i] = (float)i; b[i] = (float)(2 * i); c[i] = -1.0f; }
    CUdeviceptr da, db, dc;
    CK(cuMemAlloc(&da, bytes)); CK(cuMemAlloc(&db, bytes)); CK(cuMemAlloc(&dc, bytes));
    CK(cuMemcpyHtoD(da, a, bytes)); CK(cuMemcpyHtoD(db, b, bytes));
    void *params[] = {&da, &db, &dc, &n};
    CK(cuLaunchKernel(fn, (n + 255) / 256, 1, 1, 256, 1, 1, 0, NULL, params, NULL));
    CK(cuCtxSynchronize());
    CK(cuMemcpyDtoH(c, dc, bytes));
    int bad = 0;
    for (int i = 0; i < n; i++) if (c[i] != (float)(3 * i)) bad++;
    printf("checked %d elements, %d bad, c[%d]=%.1f\n", n, bad, n - 1, c[n - 1]);
    cuMemFree(da); cuMemFree(db); cuMemFree(dc); cuModuleUnload(mod);
    cuDevicePrimaryCtxRelease(dev); free(a); free(b); free(c);
    return bad ? 1 : 0;
}
```

Build + run: `gcc -std=c11 -Wall -Wextra -I/usr/local/cuda/include repro.c -o
repro -L/usr/local/cuda/lib64 -lcuda -lnvrtc`, then the cgroup cage (2 GiB;
device memory is NOT covered by it -- three 4 MB buffers, all freed). Output:
`checked 1048576 elements, 0 bad, c[1048575]=3145725.0`, exit 0.

## 5. Decisions for the user (RULED 2026-10-23: 4, 5, 6 = (a))

**DEC-CUDA-4, the host-array crossing (G2, and G3 with it).**
- **(a, recommended)** widen the `Array[U8]` by-address shape (`U8_BUF`,
  gitea #126) to every fixed-width numeric rank-1 `Array[T]` (at least
  `F32`; `F64`/`I32`/... are the same row work), and admit it UNCOUNTED: with
  no `array_len=` it is just the storage pointer, the length is the
  program's own argument (`cuMemcpyHtoD_v2(dst, a, 4 * n)`). A counted
  non-`U8` array keeps refusing, since "count" would have to choose between
  elements and bytes. Same contiguity fault as today for a strided view.
  The README already calls a wider element "a future capability and not a
  misbind". This answers G3 too (`nvrtcGetPTX` into an uncounted
  `Array[U8]` sized from `nvrtcGetPTXSize`). Cost: the shape row, the
  checker's admission, `extern_ffi.c`'s marshal arm and the native wrapper
  arm, plus `test_lang_extern_abi` / corpus rows.
- **(b)** no widening: the helper stages host data one element per FFI call
  (`velo_cuda_stage_set_f32(buf, i, v)`, 1M calls per vector, seconds on the
  VM), and G3/G4 go through helper buffers. No boundary change, but the
  helper grows into a marshalling layer of its own and the hello world is
  slow by construction.
- **(c)** velo-side byte packing (`bits` F32 -> 4 x U8 into an `Array[U8]`).
  A consumer workaround, listed only to reject it.

**DEC-CUDA-5, `Out[str]` (G4).** (a, recommended) the helper's
`velo_cuda_cstr` over a handle cell (no boundary change; the CUDA strings are
static, never freed); (b) admit `Out[str]` as a borrowed C-string out (copy on
read) in `@extern`.

**DEC-CUDA-6, the native skip (G5/G6).** A native program links `-lcuda`
directly, so on a box with no driver the BINARY cannot start (a loader error,
not a 77): the native row skips at configure time when CMake finds no
`libcuda` (the `VELO_HAVE_SQLITE3` posture), and the program's own
`cuInit` probe covers "driver present, no usable GPU". The VM probe needs a
runtime library-presence helper (G5). (a, recommended) exactly that; (b) the
native backend resolves `cuda`'s symbols lazily too (a second mechanism,
not recommended).

## 6. S1 plan (once DEC-CUDA-4 is ruled)

1. If 4(a): the uncounted `Array[T]` boundary shape, both backends, pins in
   `23_extern_abi.velo` against the fixture library (not CUDA).
2. G1: native lowering of a uniform out tuple (the wrapper returns a list;
   the destructuring site reads it), pins on the extern_abi fixture.
3. G5/G6: `cuda` / `nvrtc` alias rows (POSIX `libcuda.so.1`,
   `libnvrtc.so.13`; Windows `nvcuda.dll`, `nvrtc64_130_0.dll`), the include
   rows and a `-L` story for `--link-libs`, a library-presence helper.
4. The helper (section 3) in velo's runtime, `gpu/cuda.velo` (open_device,
   compile(source, name), upload/download, launch(grid, block, args), errors
   as `T ! CudaError` carrying the CUDA / NVRTC message; every handle freed on
   every path), `examples/cuda_hello.velo`.
5. Rows: the example on both backends with ABSOLUTE expected output (parity
   cannot see a shared GPU bug), an NVRTC compile-error row (the log text),
   skip 77 without libcuda / under wine.
