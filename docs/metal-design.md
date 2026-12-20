<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Metal hello world -- a `gpu.metal` binding over a C shim (gitea #1429 / #1234)

## Current state (2026-12-01): S1 LANDED (shim, module, example, gate)

**Ruled (user):** DEC-METAL-1 (a) the module is `gpu.metal` (packages, #1430:
`from gpu import metal`, beside `gpu.cuda`); DEC-METAL-2 the milestone (main
moved the epic to 0.1.5).

**Scope.** The `gpu.cuda` twin (`docs/cuda-design.md`): the LOW-LEVEL,
explicit binding; no language surface, no device-tagged Tensor, nothing moves
to the GPU implicitly. The velo surface is cuda's, name for name:
`is_available`, `open_device` / `close_device`, `compile` / `unload`, `alloc`
/ `free_buffer`, `upload` / `download`, `args` + `Args.buffer/i32/f32`,
`launch`; error `MetalError` (`code`, `source: MetalSource`, `message`).
Two differences: `alloc` and `upload` take the `Device` (a Metal buffer is made
by a device, there is no current context), and `launch` WAITS (cuda's
`download` does).

**Landed:**
- `include/velo/metal.h` + `src/velo/lib/metal.m` (runtime, velo_lib): 19
  plain C functions over Metal, Objective-C without ARC, each entry point in
  its own autorelease pool. `src/velo/lib/metal_stub.c` defines the same
  symbols off macOS with no device, so the module binds, emits and links on
  Linux, wine and MSVC and `is_available()` is False there.
- `src/velo/lang/stdlib/gpu/metal.velo`, `examples/metal_hello.velo` (1M
  floats, every element EXACT), `tests/system/scripts/metal_compile_error.velo`
  (the compiler's log line, and a kernel name the source lacks).
- `velo --link-libs` prints `-Wl,-framework,Metal` and
  `-Wl,-framework,Foundation` on macOS for a program that binds velo/metal.h
  (`program_binds_header`, the TLS row's shape).
- `tools/metal_gate.sh` (ctest `metal_gate`, RESOURCE_LOCK `gpu`): both
  programs through tools/parity.sh plus ABSOLUTE lines
  (`tests/system/scripts/metal_gate.expected`), parity-asan where build-asan/
  exists, and Apple's `leaks --atExit` on both programs built with
  `--emit-exe` ("0 leaks"; dropping the example's `close_device` defer reads
  18): Apple's ASan has no LeakSanitizer and the Objective-C shim is not
  instrumented by build-asan. Skips 77 off macOS. Off macOS the lang row
  `lang_example_metal_hello_no_gpu` pins the clean skip on the VM and, through
  codegen_parity, natively.

**NEXT:** a Tensor bridge (with cuda's S2, the T6 device tags; a later
design, gitea #1829); the VM side
runs under neither ASan nor `leaks` (it shares the shim, which the native leg
covers). `metal.m` is formatted by hand: `.clang-format` holds no ObjC
section, so the format rung and the diff-scoped tidy skip it;
`comment_hygiene` and `spdx_headers` read it.

---

## 1. The flow

`MTLCopyAllDevices()[ordinal]` (an index into Metal's list, not "the
default device") -> `newCommandQueue` ->
`newLibraryWithSource:options:error:` (MSL source, compiled by the Metal
framework's own compiler service: the Command Line Tools suffice, no Xcode, no
offline `metal` toolchain) -> `newFunctionWithName:` ->
`newComputePipelineStateWithFunction:error:` -> `newBufferWithLength:options:
MTLResourceStorageModeShared` x3 (memcpy into `contents`) -> `commandBuffer`
-> `computeCommandEncoder` -> `setComputePipelineState:` -> `setBuffer:` /
`setBytes:` per argument (argument `i` is the kernel's `[[buffer(i)]]`) ->
`dispatchThreadgroups:threadsPerThreadgroup:` -> `endEncoding` -> `commit` ->
`waitUntilCompleted` -> status check -> memcpy out of `contents` -> releases.

## 2. Why a shim, and its shape

Metal is Objective-C only. Binding `objc_msgSend` through `@extern` was
rejected in #1429: one C signature per symbol, so every message would need its
own binding and a wrong one is a silent ABI break. The shim is plain C over
opaque handles (`velo_metal_device_t *`, `_kernel_t`, `_buffer_t`,
`_dispatch_t`), bound as HOST symbols (no `lib=`) like velo/tls.h, so the
host-export scan exports them and the VM reaches them without dlopen.

**Errors live on the device.** A failing call records source (METAL: an
NSError, its code; VELO: the shim's own check, codes 1 invalid value, 2 out of
memory, 3 not found), code and message on the device every object keeps, and
answers NULL / 0; the module reads the three back into a `MetalError`. No
C-string out pointer, so cuda's `velo_cuda_cstr` cell is not needed.

**Kernel arguments need no marshalling block.** cuda builds
`cuLaunchKernel`'s `void **` with `velo/cuda_args.h`; Metal encodes each
argument with its own call (`setBuffer:` / `setBytes:`), so the module loops
over `Args` and calls `velo_metal_dispatch_set_<kind>` per argument. There is
no second copy of the cell block.

**Unified memory.** Buffers are shared storage: `upload` / `download` are
host memcpys into memory the GPU reads directly, never a device transfer. A
host `Array[F32]` crosses by address (DEC-CUDA-4's uncounted shape).

## 3. Build and link

The top-level CMakeLists.txt enables OBJC on Apple; velo_lib lists both
`metal.m` and `metal_stub.c` (the spdx boundary gate reads `add_library`'s
list, so no `target_sources`), each marked HEADER_FILE_ONLY where it is not
the platform's. On macOS velo_lib links `-framework Metal -framework
Foundation` PUBLIC; an emitted program gets them from `--link-libs`.
