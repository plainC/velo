# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
cmake_minimum_required(VERSION 3.21)
# On macOS Apple's cc finds the SDK by itself, so the compile database names
# none, and a clang-tidy of another LLVM then misses <stdio.h>. Name it, the
# one `xcrun` picks, before project() reads it.
if(CMAKE_HOST_APPLE AND NOT CMAKE_OSX_SYSROOT)
    execute_process(COMMAND xcrun --show-sdk-path
                    OUTPUT_VARIABLE VELO_MACOS_SDK
                    OUTPUT_STRIP_TRAILING_WHITESPACE
                    RESULT_VARIABLE VELO_MACOS_SDK_RC
                    ERROR_QUIET)
    if(VELO_MACOS_SDK_RC EQUAL 0 AND EXISTS "${VELO_MACOS_SDK}")
        # FORCE: an earlier configure may have cached it empty; an empty
        # value is replaced, a given SDK is kept.
        set(CMAKE_OSX_SYSROOT "${VELO_MACOS_SDK}" CACHE STRING
            "The macOS SDK (xcrun --show-sdk-path)" FORCE)
    endif()
endif()
project(velo VERSION 0.0.0 LANGUAGES C)
# The Metal shim (src/velo/lib/metal.m, the `gpu.metal` module) is
# Objective-C: Metal has no C API.
if(APPLE)
    enable_language(OBJC)
endif()

include(${CMAKE_CURRENT_SOURCE_DIR}/CMakeMacros.cmake)
# velo_add_library(): a .velo source as an ordinary static-library target.
# Included here so any subdirectory can call it; an out-of-tree host includes
# the same file directly (see cmake/VeloLibrary.cmake and tests/cmake_lib/).
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/VeloLibrary.cmake)
# velo_add_module(): a .velo source as a velo MODULE (EMB3) — the other
# packaging, a task an engine runs rather than a function a host calls. Same
# reason for including it here; src/CMakeLists.txt's VELO_MODULES loop shares
# its emit helpers, so both spellings run one emitter with one set of edges.
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/VeloModule.cmake)
# velo_c_quoted_args: the quoted library lists src/, tests/unit and bench/
# paste into a harness's link line.
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/velo_quoted_args.cmake)

# Force C11 standard across all compilers
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# No floating-point contraction anywhere velo builds: a fused multiply-add
# rounds `a * b + c` once where the VM rounds twice, and gcc in GNU mode
# (CMake's default gnu11) fuses on an FMA host and ignores the source pragma
# (include/velo/lang/fp_contract.h). The out-of-tree helpers in cmake/ say
# it too; gate `fp_contract_flags` holds both.
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang" AND NOT MSVC)
    add_compile_options(-ffp-contract=off)
endif()

# __FILE__ names a source by its path from the repo root (src/velo/core/
# scheduler.c), so the strings a log line, a raise or an assert keep are the
# same in every clone: a binary's size (gate `bin_size`) and its fault lines do
# not depend on where the tree lives. -fmacro-prefix-map, not
# -ffile-prefix-map: debug info keeps absolute paths, so a debugger or a
# sanitizer report still finds the source from any directory. MSVC's spelling
# is /d1trimfile: (undocumented; it trims the prefix from __FILE__), not given
# a root with a space (the flag would need quoting). Its root keeps CMake's
# forward slashes: cl trims a backslash __FILE__ with it too, and a native
# root's backslashes are read as escapes inside CMake 4.3's
# check_c_compiler_flag.
# --emit-exe does the same for an app's own TU on gcc and clang
# (main_emit_exe.c).
include(CheckCCompilerFlag)
if(MSVC)
    set(_velo_trim_root "${CMAKE_SOURCE_DIR}/")
    if(NOT _velo_trim_root MATCHES " ")
        check_c_compiler_flag("/d1trimfile:${_velo_trim_root}"
                              VELO_HAVE_TRIMFILE)
    endif()
    if(VELO_HAVE_TRIMFILE)
        add_compile_options("/d1trimfile:${_velo_trim_root}")
    endif()
else()
    check_c_compiler_flag("-fmacro-prefix-map=${CMAKE_SOURCE_DIR}/="
                          VELO_HAVE_MACRO_PREFIX_MAP)
    if(VELO_HAVE_MACRO_PREFIX_MAP)
        add_compile_options("-fmacro-prefix-map=${CMAKE_SOURCE_DIR}/=")
    endif()
endif()

# Enable CTest framework
enable_testing()

if(CMAKE_BUILD_TYPE STREQUAL "SanitizeThread")
    set(CTEST_TEST_TIMEOUT 10)
    # This environment variable drops ASLR address space definitions down for TSan compatibility
    set_property(GLOBAL PROPERTY TEST_ENV "TSAN_OPTIONS=aslr=0")
    # Actually instrument for ThreadSanitizer. A custom build type's per-config
    # flags (CMAKE_{C,EXE_LINKER,...}_FLAGS_SANITIZETHREAD) are empty unless set,
    # so without this the type was INERT — every target compiled + linked with no
    # -fsanitize=thread, and a "TSan" run was a plain run. -O1 keeps TSan's
    # reports fast and readable; -g + no-omit-frame-pointer give file:line frames.
    # GCC/Clang only (the maintainer runs this on Linux; MSVC has no TSan).
    if(NOT MSVC)
        set(_velo_tsan "-fsanitize=thread -g -O1 -fno-omit-frame-pointer")
        set(CMAKE_C_FLAGS_SANITIZETHREAD "${_velo_tsan}" CACHE STRING
            "C flags for the SanitizeThread build type" FORCE)
        set(CMAKE_EXE_LINKER_FLAGS_SANITIZETHREAD "-fsanitize=thread" CACHE STRING
            "exe linker flags for the SanitizeThread build type" FORCE)
        set(CMAKE_SHARED_LINKER_FLAGS_SANITIZETHREAD "-fsanitize=thread"
            CACHE STRING "shared linker flags for SanitizeThread" FORCE)
        set(CMAKE_MODULE_LINKER_FLAGS_SANITIZETHREAD "-fsanitize=thread"
            CACHE STRING "module linker flags for SanitizeThread" FORCE)
    endif()
endif()

# MSVC provides C11 <stdatomic.h> only behind this switch (VS2022 17.5+); the
# runtime leans on C11 atomics heavily. Harmless no-op on toolsets where C11
# atomics are already on by default.
if(MSVC)
    add_compile_options(/experimental:c11atomics)
endif()

# EVERY WINDOWS EXECUTABLE GETS A 16 MiB STACK. Linux gives a main thread 8 MB;
# Windows defaults to 1 MB (MSVC) / 2 MB (MinGW), and the front end is a
# recursive-descent checker whose biggest frames are 5–8.5 KB on GCC
# (`-fstack-usage`: check_call 8544 B, check_task_sig_call 7712 B,
# check_expr_impl 5008 B) and several times that under MSVC's /Od, which
# gives every temporary of a 1700-line switch its own slot. MEASURED on the
# maintainer's box (gitea #190): `0xC00000FD Stack overflow` in `__chkstk` at
# check_expr_impl's ENTRY on `task main(): return 0` — a trivial program. The
# compiler does not depend on this: it runs on its own 64 MiB stack
# (velo/lang/front_stack.h). This still sizes the host thread for a VM run, and
# for the compiler when that thread cannot start. Set here, before
# add_subdirectory, so every add_executable below inherits it — the same
# reason the flags above live at this level.
if(WIN32)
    if(MSVC)
        string(APPEND CMAKE_EXE_LINKER_FLAGS " /STACK:16777216")
    else()
        string(APPEND CMAKE_EXE_LINKER_FLAGS " -Wl,--stack,16777216")
    endif()
endif()

# NO INCREMENTAL LINKING ON MSVC (gitea #1525). An incremental relink against a
# changed runtime archive sometimes fails with LNK1235 ("corrupt or invalid
# COFF symbol table") on velo_core.lib, though the archive is written once and
# a full link of the same bytes succeeds. CMake's Debug and RelWithDebInfo
# defaults ask for /INCREMENTAL, so they are rewritten here, before
# add_subdirectory (docs/dev/windows-and-wine.md, "LNK1235").
if(MSVC)
    foreach(kind EXE SHARED MODULE)
        foreach(cfg DEBUG RELWITHDEBINFO)
            string(REGEX REPLACE "/INCREMENTAL(:YES)?( |$)" "/INCREMENTAL:NO\\2"
                   CMAKE_${kind}_LINKER_FLAGS_${cfg}
                   "${CMAKE_${kind}_LINKER_FLAGS_${cfg}}")
        endforeach()
    endforeach()
endif()

# A TU that asks for _XOPEN_SOURCE or _POSIX_C_SOURCE on macOS loses every BSD
# name (SIGWINCH, MAP_ANON, ...) unless _DARWIN_C_SOURCE is also defined;
# glibc keeps them visible. One definition here, so no TU repeats it.
if(APPLE)
    add_compile_definitions(_DARWIN_C_SOURCE)
    # The velo archives are listed twice on purpose (GNU ld resolves one pass
    # per archive); Apple's ld needs no repeat and warns about it.
    add_link_options(LINKER:-no_warn_duplicate_libraries)
endif()

# POPCNT is the one instruction velo/bitops.h cannot simply assume: it is not
# baseline x86-64, so the header dispatches on it at run time. That dispatch is
# correct everywhere and costs about 1.2 ns/op; letting the compiler assume the
# instruction instead collapses it to a single inlined `popcntq` at 0.44 ns/op
# (both MEASURED at -O2, 200M ops). The difference is inlining, which no runtime
# mechanism can recover — see the header.
#
# OFF BY DEFAULT BECAUSE IT IS A COMPATIBILITY PROMISE, not a tuning knob:
# enabling it means the binary requires a CPU with POPCNT (Nehalem / Barcelona,
# 2008 and later — the x86-64-v2 baseline RHEL 9 and several distros already
# assume). A build that runs on anything older must leave it off.
#
# The flag is GNU-spelled and x86-only, so it is gated on both; the DEFINE goes
# to every compiler, which is what lets MSVC skip its cached-CPUID check and
# call __popcnt64 directly. Nothing requires consistency between translation
# units: each picks its own arm from the same header, and every one of them has
# INTERNAL LINKAGE, so there is no ABI to mismatch. It does NOT reach the
# emitted C, which is compiled later against tools/codegen_parity.cflags or the
# user's own flags — that is the header's whole premise, so its runtime
# dispatch has to stay correct regardless of how velo itself was built.
# A Debug build of the tree checks that every keyed index announced itself
# (velo/lang/cgkeyed.h, velo_cgkeyed__home); a Release build and an emitted
# program built by its user pay nothing for it.
add_compile_definitions($<$<CONFIG:Debug>:VELO_CGKEYED_CHECK=1>)

option(VELO_ARCH_POPCNT
       "Assume the target CPU has POPCNT (x86-64-v2 / 2008+); removes the \
runtime popcount dispatch" OFF)
if(VELO_ARCH_POPCNT)
    add_compile_definitions(VELO_BITOPS_ASSUME_POPCNT=1)
    # `-mpopcnt` is the GNU spelling, and CMake sets MSVC TRUE for clang-cl —
    # which ACCEPTS the flag and needs it, because the GNU arm reads
    # __POPCNT__ and would otherwise ignore the define entirely. Only real
    # MSVC must be excluded.
    if((NOT MSVC OR CMAKE_C_COMPILER_ID MATCHES "Clang")
       AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|i[3-6]86)$")
        add_compile_options(-mpopcnt)
    endif()
endif()

# The ptrie's bits per trie level (docs/ptrie/README.md "WIDTH 5 vs 6"). It is
# private to ptrie.c: no ABI, and nothing of it reaches the emitted C. ptrie.c
# owns the default (read from its `#define` here). The define is passed only
# for a non-default width, so the *_w5 test variants
# (tests/unit/CMakeLists.txt), which pin WIDTH 5 in the default build, never
# meet a second value on their command line.
file(STRINGS ${CMAKE_SOURCE_DIR}/src/velo/lib/ptrie.c _velo_ptrie_width_line
     REGEX "^#define VELO_PTRIE_WIDTH [56]$")
string(REGEX MATCH "[56]$" VELO_PTRIE_WIDTH_DEFAULT
       "${_velo_ptrie_width_line}")
if(VELO_PTRIE_WIDTH_DEFAULT STREQUAL "")
    message(FATAL_ERROR "no '#define VELO_PTRIE_WIDTH 5|6' default in "
                        "src/velo/lib/ptrie.c")
endif()
set(VELO_PTRIE_WIDTH ${VELO_PTRIE_WIDTH_DEFAULT} CACHE STRING
    "Ptrie bits per level: 6 (64-way) or 5 (32-way); default ptrie.c's")
set_property(CACHE VELO_PTRIE_WIDTH PROPERTY STRINGS 5 6)
if(NOT VELO_PTRIE_WIDTH MATCHES "^[56]$")
    message(FATAL_ERROR "VELO_PTRIE_WIDTH must be 5 or 6, not "
                        "'${VELO_PTRIE_WIDTH}'")
endif()
if(NOT VELO_PTRIE_WIDTH EQUAL VELO_PTRIE_WIDTH_DEFAULT)
    add_compile_definitions(VELO_PTRIE_WIDTH=${VELO_PTRIE_WIDTH})
endif()

# Plain-trie K-bucket leaves (docs/ptrie/README.md "K-bucket leaves"): a
# STUDY configuration, off by default. 0 compiles them out; K in 2..64 packs a
# plain subtree of 2..K keys into one block. Private to ptrie.c like the
# width; the define is passed only when set, so a default build's command
# lines are unchanged.
set(VELO_PTRIE_KB 0 CACHE STRING
    "Ptrie K-bucket leaves: 0 (off, the default) or K in 2..64 (a study build)")
if(NOT VELO_PTRIE_KB MATCHES "^(0|[1-9][0-9]*)$" OR VELO_PTRIE_KB EQUAL 1
   OR VELO_PTRIE_KB GREATER 64)
    message(FATAL_ERROR "VELO_PTRIE_KB must be 0 or 2..64, not "
                        "'${VELO_PTRIE_KB}'")
endif()
if(NOT VELO_PTRIE_KB EQUAL 0)
    add_compile_definitions(VELO_PTRIE_KB=${VELO_PTRIE_KB})
endif()

# The ptrie node pool's backing store (docs/ptrie/README.md "The region
# heap"): ON takes the blocks the pool does not cache from the per-scheduler
# region heap (src/velo/lib/ptrie_heap.c), OFF from malloc (the A/B baseline,
# and a build where LeakSanitizer tracks every node as a malloc block). The
# define is passed only when OFF, so a default build's command lines are
# unchanged.
option(VELO_PTRIE_HEAP "ptrie node pool over the region heap (OFF: malloc)" ON)
if(NOT VELO_PTRIE_HEAP)
    add_compile_definitions(VELO_PTRIE_HEAP=0)
endif()

# A single ptrie op whose root CAS loses rebases its build onto the winner's
# root (docs/ptrie/README.md "Lost CASes"); OFF rebuilds its whole path, the
# A/B baseline. The define is passed only when OFF, so a default build's
# command lines are unchanged.
option(VELO_PTRIE_CAS_REBASE
       "ptrie: rebase a lost single-op commit (OFF: rebuild it whole)" ON)
if(NOT VELO_PTRIE_CAS_REBASE)
    add_compile_definitions(VELO_PTRIE_CAS_REBASE=0)
endif()

# Commit combining (docs/ptrie/README.md "Commit combining"): once a trie is
# contended its single ops publish on their key's lane and each lane's
# combiner applies them as one batch, one root CAS. OFF keeps every op
# retrying alone. A build dir configured while the default was OFF has OFF
# cached: it is moved to ON once (an explicit OFF given afterwards stays).
option(VELO_PTRIE_COMBINE
       "ptrie: combine contended single ops into batches (OFF: retry alone)"
       ON)
if(DEFINED CACHE{CMAKE_CACHE_MAJOR_VERSION}
   AND NOT DEFINED CACHE{VELO_PTRIE_COMBINE_DEFAULT_ON})
    if(NOT VELO_PTRIE_COMBINE)
        message(STATUS "VELO_PTRIE_COMBINE: now ON by default; this build "
                       "dir had the old default OFF cached and is moved to "
                       "ON; to keep OFF, configure again with "
                       "-DVELO_PTRIE_COMBINE=OFF")
        set(VELO_PTRIE_COMBINE ON CACHE BOOL
            "ptrie: combine contended single ops into batches (OFF: retry alone)"
            FORCE)
    endif()
endif()
set(VELO_PTRIE_COMBINE_DEFAULT_ON 1 CACHE INTERNAL
    "the build dir has seen VELO_PTRIE_COMBINE default to ON")
if(VELO_PTRIE_COMBINE)
    add_compile_definitions(VELO_PTRIE_COMBINE=1)
endif()

# Include subdirectories
add_subdirectory(include)
add_subdirectory(src)
add_subdirectory(tests)

# The memory cage on macOS, where there is no cgroup and RLIMIT_AS is refused
# (tools/macos_cage.c, gitea #961). A tool for the harnesses, never installed.
if(APPLE)
    add_executable(macos_cage tools/macos_cage.c)
    # A bench run's QoS class, where no CPU can be pinned (tools/macos_qos.c).
    add_executable(macos_qos tools/macos_qos.c)
endif()

# Benchmarks (not part of the test suite). Enable with -DVELO_BUILD_BENCH=ON.
option(VELO_BUILD_BENCH "Build the benchmark harnesses" OFF)
if(VELO_BUILD_BENCH)
    add_subdirectory(bench)
endif()

# Static-analysis target: `cmake --build build --target tidy`.
# Runs the .clang-tidy checks over src/ using the exported compile database, and
# EXITS NON-ZERO on a finding — the checks it treats as errors (bugprone-*,
# clang-analyzer-*) are all clean, so this is a pass/fail gate, not a report to
# skim.
#
# clang-tidy is single-threaded and analysing one large translation unit is slow
# (codegen.c alone is ~80s on a 4-core box, 43.6s on a 32-thread one), so drive
# it with run-clang-tidy, which analyses one file per process. Override with
#   cmake -B build -DVELO_TIDY_JOBS=2
#
# Defaults to CPUs-1 CAPPED AT 8, and the cap is the measured part. This
# target's wall clock has a FLOOR that no amount of parallelism crosses: the
# single codegen.c TU. codegen.c was ~12k lines when this was measured and is
# split BY CONCERN into siblings as it grows (codegen_gate.c/_async.c/
# _alloc.c/_cx.c, and gitea #318's codegen_seq.c/_eq.c/_ctype.c/_stmt.c)
# rather than left to grow unbounded — it is still, by a wide margin, the
# biggest single TU this target analyses, so it remains the floor these
# numbers describe.
# Jobs are only useful up to the point where everything ELSE fits inside that
# one file's analysis window. MEASURED 2026-08-24 on the 32-thread box (before
# #318; re-measure if this floor is ever load-bearing for a NEW decision):
#
#   codegen.c alone   43.6s   <- the floor
#   -j4               62.9s
#   -j8               47.6s   <- saturated; within 4s of the floor
#   -j31              48.2s   <- 23 more jobs bought NOTHING
#
# The jobs past 8 are not merely wasted, they are HARMFUL: verify.sh and the
# pre-commit hook both run this target CONCURRENTLY WITH ctest, so every job
# above the saturation point is contending with the test suite for a core.
# Capping at 8 took ctest -j16 from 55.0s to 44.7s in that configuration —
# a bigger win than any ctest -j value produced on its own.
include(ProcessorCount)
ProcessorCount(VELO_HOST_CPUS)
if(VELO_HOST_CPUS EQUAL 0)
    set(VELO_HOST_CPUS 1)
endif()
math(EXPR VELO_TIDY_JOBS_DEFAULT "${VELO_HOST_CPUS} - 1")
if(VELO_TIDY_JOBS_DEFAULT GREATER 8)
    set(VELO_TIDY_JOBS_DEFAULT 8)
endif()
if(VELO_TIDY_JOBS_DEFAULT LESS 1)
    set(VELO_TIDY_JOBS_DEFAULT 1)
endif()
set(VELO_TIDY_JOBS ${VELO_TIDY_JOBS_DEFAULT} CACHE STRING
    "Parallel jobs for the `tidy` target (default: host CPUs - 1)")

find_program(CLANG_TIDY_EXE NAMES clang-tidy)
# run-clang-tidy beside the clang-tidy found, where only clang-tidy is on PATH
# (Homebrew's llvm@21 on the Mac): without it the serial fallback below tidies
# files the compile database does not hold (a CUDA test, a Windows one).
set(VELO_TIDY_HINTS "")
if(CLANG_TIDY_EXE)
    file(REAL_PATH "${CLANG_TIDY_EXE}" VELO_TIDY_REAL)
    get_filename_component(VELO_TIDY_HINTS "${VELO_TIDY_REAL}" DIRECTORY)
endif()
find_program(RUN_CLANG_TIDY_EXE NAMES run-clang-tidy HINTS ${VELO_TIDY_HINTS})
if(RUN_CLANG_TIDY_EXE)
    add_custom_target(tidy
        # Anchored: run-clang-tidy matches this against the compile database's
        # ABSOLUTE paths, so a bare "src/.*" would also sweep the GENERATED
        # build/src/module_registry_generated.c — giving this target a different
        # scope from the serial fallback below, on a file nobody edits.
        # A CHECKED-IN generated unit under src/ (`*.gen.c` — gitea #351's
        # src/velo/lang/passes/, compiler passes written in velo) is machine
        # output carrying emitter-normal classes, gated by the freshness gate
        # instead; the negative lookbehind keeps it out, the reason
        # .clang-format-ignore keeps it out of the formatter (the module units
        # under modules/ never reach this regex at all). The negative
        # lookahead keeps out the vendored zlib, stb_image and libsodium
        # (src/velo/lib/zlib/, src/velo/lib/stb/, src/velo/lib/sodium/:
        # upstream's files, unchanged).
        COMMAND ${RUN_CLANG_TIDY_EXE} -p ${CMAKE_BINARY_DIR}
                -clang-tidy-binary ${CLANG_TIDY_EXE}
                -j ${VELO_TIDY_JOBS} -quiet
                "${CMAKE_CURRENT_SOURCE_DIR}/src/(?!velo/lib/(zlib|stb|sodium)/).*(?<!\\.gen)(?<!vm_goto_check_ndebug)\\.c$"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/(unit|integration)/.*\\.c"
                "${CMAKE_CURRENT_SOURCE_DIR}/bench/.*\\.c"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/bench/.*\\.c"
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "clang-tidy over src/ + tests/ + bench/ (${VELO_TIDY_JOBS} jobs)"
        VERBATIM)
elseif(CLANG_TIDY_EXE)
    # No parallel driver: one process over every file. Correct, just slower.
    file(GLOB_RECURSE VELO_TIDY_SOURCES CONFIGURE_DEPENDS
         ${CMAKE_CURRENT_SOURCE_DIR}/src/*.c
         ${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/*.c
         ${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/*.c
         ${CMAKE_CURRENT_SOURCE_DIR}/tests/bench/*.c)
    if(VELO_BUILD_BENCH)
        file(GLOB VELO_TIDY_BENCH_SOURCES CONFIGURE_DEPENDS
             ${CMAKE_CURRENT_SOURCE_DIR}/bench/*.c)
        # bench_ptrie_rss.c has a database entry only with POOL_STATS.
        if(NOT CMAKE_C_FLAGS MATCHES "VELO_PTRIE_POOL_STATS")
            list(FILTER VELO_TIDY_BENCH_SOURCES EXCLUDE REGEX
                 "/bench_ptrie_rss\\.c$")
        endif()
        list(APPEND VELO_TIDY_SOURCES ${VELO_TIDY_BENCH_SOURCES})
    endif()
    # The same `*.gen.c` exclusion as the run-clang-tidy regex above.
    list(FILTER VELO_TIDY_SOURCES EXCLUDE REGEX "\\.gen\\.c$")
    # The vendored zlib, stb_image and libsodium, as the lookahead above.
    list(FILTER VELO_TIDY_SOURCES EXCLUDE REGEX "/src/velo/lib/(zlib|stb|sodium)/")
    # vm.c compiled the goto way (gitea #410 S3): no compile-database entry
    # on a VELO_VM_DISPATCH=goto build, and vm.c itself is tidied anyway.
    list(FILTER VELO_TIDY_SOURCES EXCLUDE REGEX "/vm_goto_check(_ndebug)?\\.c$")
    add_custom_target(tidy
        COMMAND ${CLANG_TIDY_EXE} -p ${CMAKE_BINARY_DIR} ${VELO_TIDY_SOURCES}
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "Running clang-tidy over src/ + tests/ + bench/"
        VERBATIM)
endif()

# box_clocks_tooling's seam: a case registered after every directory, which
# the deferred box-clock walk (tests/CMakeLists.txt) must still scale.
if(DEFINED ENV{VELO_BOX_CLOCKS_LATE_CASE})
    add_test(NAME box_clock_late_case COMMAND ${CMAKE_COMMAND} -E true)
    set_tests_properties(box_clock_late_case PROPERTIES TIMEOUT 100)
endif()
