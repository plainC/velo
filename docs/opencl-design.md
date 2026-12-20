<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# OpenCL hello world: a `gpu.opencl` binding over `@extern` (gitea #1698)

## Current state (2026-12-01): S1 LANDED (module, example, gate, R185)

`gpu.opencl` is the third member of the `gpu` family, after `gpu.cuda`
(docs/cuda-design.md) and `gpu.metal`: the same LOW-LEVEL, explicit surface
(`open_device`, `compile`, `alloc` / `upload` / `download`, `args`, `launch`,
the releases; names R185), over the OpenCL C API, so one binding runs on
Intel, NVIDIA and AMD GPUs on Linux and Windows. Proven with
`examples/opencl_hello.velo` (1M floats, every element EXACT) on both
backends: super's RTX 4070 (NVIDIA ICD) and its Ryzen 9950X iGPU (Mesa
rusticl, `RUSTICL_ENABLE=radeonsi`), ThinkWin's RTX 3060 and Intel UHD 750
(MSVC). Gate: `opencl_gate` (tools/opencl_gate.sh; Windows:
tests/system/opencl_gate_win.py).

**Open:** a None-only function-pointer `@extern` handle (section 3) would
retire velo/opencl.h's two macros; it is new surface and needs a naming
ruling, so it is a follow-up. A Tensor bridge is the T6 device story's, as
for cuda: a later design (gitea #1829).

---

## 1. Why OpenCL, and the flow

User ruling 2026-12-01: a plain C API (it binds through `@extern`, no shim),
kernels compiled from SOURCE at run time (`clBuildProgram`, the NVRTC /
`newLibraryWithSource:` analogue), and one ICD loader that dispatches to every
installed vendor driver. Level Zero takes SPIR-V only and SYCL is C++.

`clGetPlatformIDs` -> per platform `clGetDeviceIDs` (GPUs, then the other
types) -> `clCreateContext` (one device) ->
`clCreateCommandQueue` (in-order; the 1.2 call, which every ICD keeps and
wine's `opencl.dll` is limited to) ->
`clCreateProgramWithSource` + `clBuildProgram`, and on failure
`clGetProgramBuildInfo(CL_PROGRAM_BUILD_LOG)` into the error's message ->
`clCreateKernel` -> `clCreateBuffer` x3 -> blocking `clEnqueueWriteBuffer` x2
-> `clSetKernelArg` per argument -> `clEnqueueNDRangeKernel` -> `clFinish`
-> blocking `clEnqueueReadBuffer` -> the releases.

**Device numbering.** `open_device(n)` numbers every device of every platform,
GPUs first (platform order, then device order), then the rest: deterministic
for one environment, and `open_device(0)` is a GPU whenever there is one.
`device_count()` says how many. Mesa's rusticl shows its devices only when
`RUSTICL_ENABLE` names a driver, so super's default list is the NVIDIA card
alone and `RUSTICL_ENABLE=radeonsi` puts the AMD iGPU first (rusticl is
platform 0 there).

**Keep each launch short on an iGPU.** A kernel that runs long enough
occupies the compute ring past the driver's watchdog: on super's Ryzen iGPU
(rusticl) one 4096^3 matmul launch tripped the amdgpu compute-ring watchdog,
and the ring was reset (it recovered, but the launch's result was lost).
A program that targets an integrated GPU splits big work into several
launches that each finish well inside the watchdog's window (seconds, not
tens of seconds), as the gate's programs do (a million elements, 12 MB).
A discrete card with no display attached has a far longer limit, but the same
habit keeps one program portable across both.

## 2. Marshalling: the cuda module's cells, no new copy

OpenCL takes every kernel argument BY ADDRESS (`clSetKernelArg(k, i, size,
const void *value)`), the ND-range sizes as `const size_t *`, and hands back
platform and device handles in caller arrays. `@extern` spells none of these,
and the one copy of "a C value at an address" is velo/cuda_args.h's cell
block (plain memory, links nothing). The module sets a cell (`set_i32`,
`set_f32`, `set_ptr` for a `cl_mem`, `set_u64` for a size) and passes
`cell(i)`; one reader was added, `velo_cuda_args_ptr`, for the handle arrays
(a run of cells IS a C array of pointers: cuda_args.c asserts a cell is one
pointer wide). `gpu.metal` encodes each argument with its own shim call, so
there was nothing shared to generalize.

## 3. The callbacks: velo/opencl.h

`clCreateContext` and `clBuildProgram` take a notification FUNCTION pointer
that <CL/cl.h> spells inline, with no typedef. The module always passes None.
An `@extern` handle must name an OBJECT-pointer type (codegen_struct.c's
handle guard: handles ride `void *` slots), and ISO C forbids passing a
`void *` where a function pointer goes (`-pedantic-errors`). So the module
includes `velo/opencl.h`, a header-only file velo's own build never compiles:
it includes <CL/cl.h> (pinning `CL_TARGET_OPENCL_VERSION` to 300 when unset,
and admitting the deprecated 1.2 `clCreateCommandQueue`) and redefines the
two calls as function-like macros that pass NULL there. The VM binds the real symbols and passes the same NULL through libffi.

## 4. Platforms and the build

- Library alias `OpenCL` (dynlib.c): `libOpenCL.so.1` / `libOpenCL.so` on
  POSIX, `OpenCL.dll` on Windows; `--link-libs` prints `-lOpenCL`
  (`OpenCL.lib` under MSVC). No macOS row: Apple's OpenCL is a framework, and
  `gpu.metal` is the Mac's binding.
- CMake `VELO_HAVE_OPENCL` (the ICD loader + <CL/cl.h>, CUDA's toolkit roots
  searched too: on Windows the CUDA toolkit ships `include/CL` and
  `lib/x64/OpenCL.lib`; on Linux the distro's `opencl-headers` +
  `ocl-icd-opencl-dev`) only decides which suites run, never a program's
  answer: `opencl.is_available()` is what exits 77.
- `tests/unit/test_opencl_codes.c` pins the mirrored CL_* numbers and the
  boundary widths against the real header.

## 5. The gate

`opencl_gate` runs three programs (the example,
`tests/system/scripts/opencl_compile_error.velo`, whose log must name the
undefined identifier, and `tests/system/scripts/opencl_refcounts.velo`, which
holds one extra reference to every object the module made and reads the
driver's reference count after the module's release: LeakSanitizer cannot
see a missed `clRelease*`, its suppression hides every libOpenCL stack)
through `tools/parity.sh` once per device, each output
holding every line of `tests/system/scripts/opencl_gate.expected`; then, with
`build-asan/`, `tools/parity-asan.sh` and the ASan VM on device 0
(`protect_shadow_gap=0`, cuda's reason). RESOURCE_LOCK `gpu`; nightly set
(`nightly-opencl` row). The no-device twin `lang_example_opencl_hello_no_gpu`
pins the exit-77 skip where CMake found no OpenCL. Under wine (the nightly's
`win_system_tests`, outside the `gpu` lock) wine's `opencl.dll` bridges to
the host's driver, so that row usually RUNS the vector add on the host GPU
and passes on its exact success line, as the CUDA twin may.
