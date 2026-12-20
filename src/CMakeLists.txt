# SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Add this right below find_package or project() blocks
find_package(Threads REQUIRED)

# Layered build. Dependencies point strictly downward:
#
#   velo_core <- velo_lib <- velo_lang_rt <- velo_lang <- velo_apps <- velo
#
# Each layer is its own static library. The PRIVATE linkage warnings below are
# applied per layer, so an accidental upward dependency (e.g. a core source
# reaching into a shell or lib symbol) fails to link rather than silently
# compiling. Consumers (the executable, tests, benchmarks) link only the layers
# they exercise; each layer transitively pulls the ones below it.

# Include dirs shared by every layer.
set(VELO_INCLUDE_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR})

# --- Layer 1: core runtime ---------------------------------------------------
# The scheduling substrate "needed by everybody": engine, scheduler, tasks,
# messaging, sync/thread primitives, QSBR, IPC, logging. The CLI parser is NOT
# here: it belongs to the executable, and the log module exposes a string-driven
# configuration seam so the engine never depends on the CLI.
add_library(velo_core STATIC
            velo/core/arena.c
            velo/core/secure_zero.c
            velo/core/memstats.c
            velo/core/chan.c
            velo/core/decimal.c
            velo/core/chan_host.c
            velo/core/connect.c
            velo/core/cpu_topology.c
            velo/core/debug.c
            velo/core/dynlib.c
            velo/core/engine.c
            velo/core/extern_pool.c
            velo/core/extern_tier.c
            velo/core/foreign_producer.c
            velo/core/lang_cluster.c
            velo/core/launcher.c
            velo/core/launcher_win.c
            velo/core/launcher_hook.c
            velo/core/stop_signal.c
            velo/core/exit_restore.c
            velo/core/file.c
            velo/core/file_mutate.c
            velo/core/file_query.c
            velo/core/file_map.c
            velo/core/file_session.c
            velo/core/file_nowait.c
            velo/core/file_win_meta.c
            velo/core/file_win_root.c
            velo/core/future.c
            velo/core/io.c
            velo/core/ipc.c
            velo/core/module_loader.c
            velo/core/offload.c
            velo/core/nursery.c
            velo/core/periodic.c
            velo/core/memory_budget.c
            velo/core/session.c
            velo/core/world.c
            velo/core/world_fs.c
            velo/core/session_env.c
            velo/core/region.c
            velo/core/scheduler.c
            velo/core/schedstats.c
            velo/core/task.c
            velo/core/mailbox.c
            velo/core/module.c
            velo/core/task_pipeline.c
            velo/core/task_stdio.c
            velo/core/text_out.c
            velo/core/termination.c
            velo/utils/log.c
            velo/utils/logging.c
            velo/core/sync.c
            velo/core/thread.c
            velo/core/timer.c
            velo/core/addrspace.c
            velo/core/spsc_queue.c
            velo/core/stack_floor.c
            velo/core/qsbr.c
            velo/core/ref.c)
target_include_directories(velo_core PUBLIC ${VELO_INCLUDE_DIRS})
# ${CMAKE_DL_LIBS} = -ldl on Linux (for the dynlib shim's dlopen/dlsym/dlclose),
# empty on Windows (LoadLibrary lives in the always-linked kernel32). PUBLIC so
# the executable and tests that link core inherit it.
target_link_libraries(velo_core PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
# Winsock (gitea #129 S1): core owns ipc.c's Winsock arm and io.c's WSAPoll
# backend, and every scheduler's IO wakeup is a loopback socket pair, so every
# Windows consumer of core needs ws2_32. PUBLIC for the same reason as above.
# (MSVC's `#pragma comment(lib, "ws2_32")` is unnecessary while CMake carries
# it; an emitted program's link line gets it from `velo --link-libs`.)
if(WIN32)
    target_link_libraries(velo_core PUBLIC ws2_32)
endif()

# --- Layer 2: collections & formats -----------------------------------------
# Data structures and parsers built on top of core. Not needed by the scheduler
# itself, so they sit above core rather than inside it.
add_library(velo_lib STATIC
            velo/lib/ptrie.c
            velo/lib/ptrie_gc.c
            velo/lib/ptrie_heap.c
            velo/lib/ptrie_pool.c
            velo/lib/ptrie_writer.c
            velo/lib/hashmap.c
            velo/lib/json.c
            velo/lib/lisp.c
            velo/lib/lisp_eval.c
            velo/lib/lisp_repl.c
            velo/lib/lisp_session.c
            velo/lib/regex.c
            velo/lib/csprng.c
            velo/lib/hashkey.c
            velo/lib/profile.c
            velo/lib/tls.c
            velo/lib/os_env.c
            velo/lib/subprocess.c
            velo/lib/term.c
            velo/lib/term_decode.c
            velo/lib/term_width.c
            velo/lib/cuda_args.c
            velo/lib/metal.m
            velo/lib/metal_stub.c
            velo/lib/tz.c
            velo/lib/zlibcore.c
            velo/lib/imagecore.c
            velo/lib/imageops.c
            velo/lib/imagepng.c
            velo/lib/zlib/adler32.c
            velo/lib/zlib/crc32.c
            velo/lib/zlib/deflate.c
            velo/lib/zlib/inffast.c
            velo/lib/zlib/inflate.c
            velo/lib/zlib/inftrees.c
            velo/lib/zlib/trees.c
            velo/lib/zlib/zutil.c
            velo/lib/sodiumcore.c
            velo/lib/sodium/crypto_aead/aegis128l/aead_aegis128l.c
            velo/lib/sodium/crypto_aead/aegis128l/aegis128l_aesni.c
            velo/lib/sodium/crypto_aead/aegis128l/aegis128l_armcrypto.c
            velo/lib/sodium/crypto_aead/aegis128l/aegis128l_soft.c
            velo/lib/sodium/crypto_aead/aegis256/aead_aegis256.c
            velo/lib/sodium/crypto_aead/aegis256/aegis256_aesni.c
            velo/lib/sodium/crypto_aead/aegis256/aegis256_armcrypto.c
            velo/lib/sodium/crypto_aead/aegis256/aegis256_soft.c
            velo/lib/sodium/crypto_aead/xchacha20poly1305/aead_xchacha20poly1305.c
            velo/lib/sodium/crypto_box/crypto_box.c
            velo/lib/sodium/crypto_box/crypto_box_easy.c
            velo/lib/sodium/crypto_box/crypto_box_seal.c
            velo/lib/sodium/crypto_box/curve25519xchacha20poly1305/box_curve25519xchacha20poly1305.c
            velo/lib/sodium/crypto_box/curve25519xchacha20poly1305/box_seal_curve25519xchacha20poly1305.c
            velo/lib/sodium/crypto_box/curve25519xsalsa20poly1305/box_curve25519xsalsa20poly1305.c
            velo/lib/sodium/crypto_core/ed25519/ref10/ed25519_ref10.c
            velo/lib/sodium/crypto_core/hchacha20/core_hchacha20.c
            velo/lib/sodium/crypto_core/hsalsa20/ref2/core_hsalsa20_ref2.c
            velo/lib/sodium/crypto_core/keccak1600/armsha3/keccak1600_armsha3.c
            velo/lib/sodium/crypto_core/keccak1600/keccak1600.c
            velo/lib/sodium/crypto_core/keccak1600/ref/keccak1600_ref.c
            velo/lib/sodium/crypto_core/salsa/ref/core_salsa_ref.c
            velo/lib/sodium/crypto_core/softaes/softaes.c
            velo/lib/sodium/crypto_generichash/blake2b/generichash_blake2.c
            velo/lib/sodium/crypto_generichash/blake2b/ref/blake2b-compress-avx2.c
            velo/lib/sodium/crypto_generichash/blake2b/ref/blake2b-compress-ref.c
            velo/lib/sodium/crypto_generichash/blake2b/ref/blake2b-compress-sse41.c
            velo/lib/sodium/crypto_generichash/blake2b/ref/blake2b-compress-ssse3.c
            velo/lib/sodium/crypto_generichash/blake2b/ref/blake2b-ref.c
            velo/lib/sodium/crypto_generichash/blake2b/ref/generichash_blake2b.c
            velo/lib/sodium/crypto_generichash/crypto_generichash.c
            velo/lib/sodium/crypto_hash/crypto_hash.c
            velo/lib/sodium/crypto_hash/sha256/cp/hash_sha256_cp.c
            velo/lib/sodium/crypto_hash/sha256/hash_sha256.c
            velo/lib/sodium/crypto_hash/sha3/hash_sha3.c
            velo/lib/sodium/crypto_hash/sha512/cp/hash_sha512_cp.c
            velo/lib/sodium/crypto_hash/sha512/hash_sha512.c
            velo/lib/sodium/crypto_kdf/blake2b/kdf_blake2b.c
            velo/lib/sodium/crypto_kdf/crypto_kdf.c
            velo/lib/sodium/crypto_kem/crypto_kem.c
            velo/lib/sodium/crypto_kem/mlkem768/kem_mlkem768.c
            velo/lib/sodium/crypto_kem/mlkem768/ref/kem_mlkem768_ref.c
            velo/lib/sodium/crypto_kem/xwing/kem_xwing.c
            velo/lib/sodium/crypto_kx/crypto_kx.c
            velo/lib/sodium/crypto_onetimeauth/poly1305/donna/poly1305_donna.c
            velo/lib/sodium/crypto_onetimeauth/poly1305/onetimeauth_poly1305.c
            velo/lib/sodium/crypto_onetimeauth/poly1305/sse2/poly1305_sse2.c
            velo/lib/sodium/crypto_pwhash/argon2/argon2.c
            velo/lib/sodium/crypto_pwhash/argon2/argon2-core.c
            velo/lib/sodium/crypto_pwhash/argon2/argon2-encoding.c
            velo/lib/sodium/crypto_pwhash/argon2/argon2-fill-block-avx2.c
            velo/lib/sodium/crypto_pwhash/argon2/argon2-fill-block-avx512f.c
            velo/lib/sodium/crypto_pwhash/argon2/argon2-fill-block-neon.c
            velo/lib/sodium/crypto_pwhash/argon2/argon2-fill-block-ref.c
            velo/lib/sodium/crypto_pwhash/argon2/argon2-fill-block-ssse3.c
            velo/lib/sodium/crypto_pwhash/argon2/blake2b-long.c
            velo/lib/sodium/crypto_pwhash/argon2/pwhash_argon2i.c
            velo/lib/sodium/crypto_pwhash/argon2/pwhash_argon2id.c
            velo/lib/sodium/crypto_pwhash/crypto_pwhash.c
            velo/lib/sodium/crypto_scalarmult/crypto_scalarmult.c
            velo/lib/sodium/crypto_scalarmult/curve25519/ref10/x25519_ref10.c
            velo/lib/sodium/crypto_scalarmult/curve25519/sandy2x/curve25519_sandy2x.c
            velo/lib/sodium/crypto_scalarmult/curve25519/sandy2x/fe51_invert.c
            velo/lib/sodium/crypto_scalarmult/curve25519/sandy2x/fe_frombytes_sandy2x.c
            velo/lib/sodium/crypto_scalarmult/curve25519/scalarmult_curve25519.c
            velo/lib/sodium/crypto_secretbox/crypto_secretbox.c
            velo/lib/sodium/crypto_secretbox/crypto_secretbox_easy.c
            velo/lib/sodium/crypto_secretbox/xchacha20poly1305/secretbox_xchacha20poly1305.c
            velo/lib/sodium/crypto_secretbox/xsalsa20poly1305/secretbox_xsalsa20poly1305.c
            velo/lib/sodium/crypto_secretstream/xchacha20poly1305/secretstream_xchacha20poly1305.c
            velo/lib/sodium/crypto_sign/crypto_sign.c
            velo/lib/sodium/crypto_sign/ed25519/ref10/keypair.c
            velo/lib/sodium/crypto_sign/ed25519/ref10/open.c
            velo/lib/sodium/crypto_sign/ed25519/ref10/sign.c
            velo/lib/sodium/crypto_sign/ed25519/sign_ed25519.c
            velo/lib/sodium/crypto_stream/chacha20/dolbeau/chacha20_dolbeau-avx2.c
            velo/lib/sodium/crypto_stream/chacha20/dolbeau/chacha20_dolbeau-ssse3.c
            velo/lib/sodium/crypto_stream/chacha20/ref/chacha20_ref.c
            velo/lib/sodium/crypto_stream/chacha20/stream_chacha20.c
            velo/lib/sodium/crypto_stream/salsa20/ref/salsa20_ref.c
            velo/lib/sodium/crypto_stream/salsa20/stream_salsa20.c
            velo/lib/sodium/crypto_stream/salsa20/xmm6int/salsa20_xmm6int-avx2.c
            velo/lib/sodium/crypto_stream/salsa20/xmm6int/salsa20_xmm6int-sse2.c
            velo/lib/sodium/crypto_stream/salsa20/xmm6/salsa20_xmm6.c
            velo/lib/sodium/crypto_stream/xchacha20/stream_xchacha20.c
            velo/lib/sodium/crypto_stream/xsalsa20/stream_xsalsa20.c
            velo/lib/sodium/crypto_verify/verify.c
            velo/lib/sodium/crypto_xof/shake128/ref/shake128_ref.c
            velo/lib/sodium/crypto_xof/shake128/xof_shake128.c
            velo/lib/sodium/crypto_xof/shake256/ref/shake256_ref.c
            velo/lib/sodium/crypto_xof/shake256/xof_shake256.c
            velo/lib/sodium/randombytes/internal/randombytes_internal_random.c
            velo/lib/sodium/randombytes/randombytes.c
            velo/lib/sodium/randombytes/sysrandom/randombytes_sysrandom.c
            velo/lib/sodium/sodium/codecs.c
            velo/lib/sodium/sodium/core.c
            velo/lib/sodium/sodium/runtime.c
            velo/lib/sodium/sodium/utils.c)
target_link_libraries(velo_lib PUBLIC velo_core)
# libm for the image ops' curves and filters (imageops.c); MSVC's CRT has it.
if(NOT MSVC)
    target_link_libraries(velo_lib PUBLIC m)
endif()

# The vendored zlib, listed above where the spdx_headers gate reads a
# target's sources (docs/zlib-design.md section 2; src/velo/lib/zlib/
# VENDOR.txt): upstream files unchanged, every external symbol renamed
# velo_z_* by a force-included header (gate zlib_symbols), and its warnings
# off on MSVC (upstream checks its code, not this tree's gates).
set(VELO_ZLIB_SOURCES
    velo/lib/zlib/adler32.c
    velo/lib/zlib/crc32.c
    velo/lib/zlib/deflate.c
    velo/lib/zlib/inffast.c
    velo/lib/zlib/inflate.c
    velo/lib/zlib/inftrees.c
    velo/lib/zlib/trees.c
    velo/lib/zlib/zutil.c)
set(_velo_zprefix "${CMAKE_CURRENT_SOURCE_DIR}/velo/lib/zlib/velo_zprefix.h")
if(MSVC)
    set_source_files_properties(${VELO_ZLIB_SOURCES} PROPERTIES
                                COMPILE_OPTIONS "/FI${_velo_zprefix};/W0")
else()
    set_source_files_properties(${VELO_ZLIB_SOURCES} PROPERTIES
                                COMPILE_OPTIONS "-include;${_velo_zprefix}")
endif()

# The vendored libsodium subset, listed above (docs/sodium-design.md section
# 2; src/velo/lib/sodium/VENDOR.txt): upstream files unchanged, configured by
# velo_sodium_config.h (the per-platform macro table configure would write)
# and renamed velo_sodium_* by velo_sodium_prefix.h (gate sodium_symbols),
# both force-included in that order; configure's -fno-strict-aliasing and
# -fno-strict-overflow, which the code is written for; its warnings off
# (upstream checks its code, not this tree's gates). The SIMD variants pick
# their instruction sets by pragma, so no per-file -m flag.
file(GLOB_RECURSE VELO_SODIUM_SOURCES
     RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}
     ${CMAKE_CURRENT_SOURCE_DIR}/velo/lib/sodium/*.c)
set(_velo_sodium_dir "${CMAKE_CURRENT_SOURCE_DIR}/velo/lib/sodium")
set(_velo_sodium_config "${_velo_sodium_dir}/velo_sodium_config.h")
set(_velo_sodium_prefix "${_velo_sodium_dir}/velo_sodium_prefix.h")
if(MSVC)
    set_source_files_properties(${VELO_SODIUM_SOURCES} PROPERTIES
        COMPILE_OPTIONS
        "/FI${_velo_sodium_config};/FI${_velo_sodium_prefix};/I${_velo_sodium_dir}/include/sodium;/W0")
else()
    set_source_files_properties(${VELO_SODIUM_SOURCES} PROPERTIES
        COMPILE_OPTIONS
        "-include;${_velo_sodium_config};-include;${_velo_sodium_prefix};-I${_velo_sodium_dir}/include/sodium;-fno-strict-aliasing;-fno-strict-overflow;-w")
    # The CPU probe reads XCR0 through _xgetbv only under HAVE__XGETBV (MSVC
    # has it built in); without it AVX, AVX2 and AVX-512 never dispatch. The
    # instruction runs only after CPUID reports OSXSAVE.
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64|i.86")
        set_property(SOURCE velo/lib/sodium/sodium/runtime.c APPEND PROPERTY
                     COMPILE_OPTIONS "-mxsave;-DHAVE__XGETBV=1;-include;immintrin.h")
    endif()
endif()

# The `gpu.metal` module's shim (velo/metal.h), both halves listed above and
# one of them compiled: on macOS metal.m, Objective-C over the Metal and
# Foundation frameworks (OBJC is enabled in the top-level CMakeLists.txt),
# which link into every target that links velo_lib (an emitted program gets
# them from `velo --link-libs`); elsewhere metal_stub.c, the same symbols with
# no device and no dependency, so the module binds and links on every platform
# and its programs skip 77.
if(APPLE)
    set_source_files_properties(velo/lib/metal_stub.c PROPERTIES
                                HEADER_FILE_ONLY ON)
    target_link_libraries(velo_lib PUBLIC "-framework Metal"
                                          "-framework Foundation")
    set(_velo_metal_items "-Wl,-framework,Metal" "-Wl,-framework,Foundation")
else()
    set_source_files_properties(velo/lib/metal.m PROPERTIES
                                HEADER_FILE_ONLY ON)
    set(_velo_metal_items "")
endif()
# The frameworks again for the gates that link the runtime archives by PATH
# (CMake's usage requirements do not travel with a path), VELO_TLS_LINK's
# class: quoted for a compile definition, `;`-joined for a tool argument.
velo_c_quoted_args(_velo_metal_link ${_velo_metal_items})
set(VELO_METAL_LINK "${_velo_metal_link}"
    CACHE INTERNAL "the Metal frameworks a generated unit must link, or empty")
string(REPLACE ";" "$<SEMICOLON>" _velo_metal_list "${_velo_metal_items}")
set(VELO_METAL_LINK_LIST "${_velo_metal_list}"
    CACHE INTERNAL "VELO_METAL_LINK for a `;`-separated tool argument")

# OpenSSL: the TLS shim's backend (gitea #126 / G16, DEC-CLS-4).
#
# THE POSTURE IS CBLAS's, NOT sqlite3's, and the difference decides where the
# `-l` comes from. sqlite3 is bound by a velo program's OWN `@extern`, so velo
# never links it and detection exists only so suites can skip. Here the OpenSSL
# calls live in velo's own C (src/velo/lib/tls.c, the shim DEC-CLS-4(c) ruled
# for, because `SSL_set_fd`/`SSL_read` cannot cross the `@extern` boundary), so
# `libvelo_lib` links it — and therefore so must every program the C backend
# emits, which is why `velo --link-libs` grows a runtime row for it (src/velo/
# main_emit.c, beside CBLAS's) rather than deriving one from a `lib=` alias that
# does not exist.
#
# BOTH PLATFORMS since gitea #129 S3 (DEC-129-7): Windows uses the SAME
# OpenSSL arm of tls.c (a MinGW cross build finds tools/mingw_deps.sh's static
# OpenSSL through cmake/mingw-w64.cmake's prefix; MSVC finds vcpkg's through
# its toolchain file — S5 verifies that one on the maintainer's box). The arm's
# only platform seams (socket mode, the Winsock peer-close codes) are local
# `#if`s in tls.c. An SChannel arm stays deferred.
#
# A MISS IS A STATUS MESSAGE, NEVER A FAILURE (the VELO_EXTERN/libffi idiom): a
# machine without OpenSSL is a supported configuration, velo/tls.h's stub arm
# compiles there, `tls.available()` answers false, and the ctest rows that need
# a real handshake skip 77.
find_package(OpenSSL)

# The ONE path of a find-module result that may name a library per build
# configuration: FindOpenSSL's MSVC branch answers
# `optimized;<release>;debug;<debug>` when it finds both (vcpkg's layout)
# under a multi-config generator or a set CMAKE_BUILD_TYPE, and a `;`
# pasted into a compile definition splits it. The release path is taken
# (either configuration links a C-ABI import library; the release one is
# what an app ships against); a plain path passes through.
function(velo_single_library_path out value)
    if(NOT value)
        set(${out} "" PARENT_SCOPE)
        return()
    endif()
    list(FIND value optimized _opt)
    if(_opt GREATER -1)
        math(EXPR _opt "${_opt} + 1")
        list(GET value ${_opt} value)
    else()
        list(REMOVE_ITEM value general debug)
        list(GET value 0 value)
    endif()
    set(${out} "${value}" PARENT_SCOPE)
endfunction()

if(OpenSSL_FOUND AND TARGET OpenSSL::SSL AND TARGET OpenSSL::Crypto)
    set(VELO_HAVE_TLS 1 CACHE INTERNAL "the tls module's cases can run")
    velo_single_library_path(_velo_ssl_path "${OPENSSL_SSL_LIBRARY}")
    velo_single_library_path(_velo_crypto_path "${OPENSSL_CRYPTO_LIBRARY}")
    # The PATHS, for the gates that link a generated unit from a CMake-built
    # list instead of asking `velo --link-libs` — VELO_CBLAS_LINK's exact
    # class, and the SAME reason: the velo archives reach a generated
    # program's link by PATH, so CMake's usage requirements do not travel with
    # them and velo_lib's own system dependencies have to be repeated. Without
    # this, a lang case that binds anything from velo/tls.h fails to link in
    # tests/unit/test_lang_codegen_*.c with an undefined `SSL_new`, while the
    # same case passes through tools/parity.sh (which asks --link-libs).
    # Quoted through velo_c_quoted_args for a compile definition (OpenSSL
    # may sit under `C:/Program Files`); `;`-joined for a tool argument
    # (VELO_TLS_LINK_LIST).
    set(_velo_tls_items "${_velo_ssl_path}" "${_velo_crypto_path}")
    # The directory `velo --link-libs` names with -L when the C compiler does
    # not search it by itself (Homebrew's /opt/homebrew/lib on Apple Silicon).
    get_filename_component(_velo_tls_dir "${_velo_ssl_path}" DIRECTORY)
    set(_velo_tls_libdir "")
    if(NOT _velo_tls_dir IN_LIST CMAKE_C_IMPLICIT_LINK_DIRECTORIES)
        set(_velo_tls_libdir "${_velo_tls_dir}")
    endif()
    set(VELO_TLS_LIB_DIR "${_velo_tls_libdir}" CACHE INTERNAL
        "the -L directory --link-libs prints ahead of -lssl, or empty")
    # WINDOWS: a STATIC libcrypto (tools/mingw_deps.sh's `no-shared` build)
    # carries undefined references into Winsock (BIO sockets, gai_strerrorA),
    # crypt32 (the CAPI/ROOT store) and gdi32/user32/advapi32 (the entropy and
    # registry paths) -- its pkg-config Libs.private says `-lws2_32 -lgdi32
    # -lcrypt32` -- and FindOpenSSL's imported targets carry NONE of them
    # (INTERFACE_LINK_LIBRARIES is empty unless OPENSSL_USE_STATIC_LIBS was
    # set before the search). They go ON THE IMPORTED TARGET, not beside it
    # on velo_lib: measured, a plain `target_link_libraries(velo_lib ...
    # ws2_32)` lets CMake's de-duplication keep velo_core's EARLIER ws2_32
    # and drop this one, so `-lws2_32` lands BEFORE libcrypto.a and GNU ld
    # leaves gai_strerrorA undefined (test_eval_command.exe). Declared as
    # libcrypto's own dependency, ws2_32 is ordered after it. Harmless against
    # a shared OpenSSL (vcpkg's default on MSVC): system import libraries
    # every Windows program can link.
    if(WIN32)
        set_property(TARGET OpenSSL::Crypto APPEND PROPERTY
                     INTERFACE_LINK_LIBRARIES ws2_32 crypt32 gdi32 user32
                     advapi32)
    endif()
    target_link_libraries(velo_lib PUBLIC OpenSSL::SSL OpenSSL::Crypto)
    # The `-l` spelling is GNU ld's; MSVC builds no generated-unit gate that
    # reads VELO_TLS_LINK (test_lang_codegen is POSIX-only).
    if(MINGW)
        list(APPEND _velo_tls_items -lws2_32 -lcrypt32 -lgdi32 -luser32
             -ladvapi32)
    endif()
    velo_c_quoted_args(_velo_tls_link ${_velo_tls_items})
    set(VELO_TLS_LINK "${_velo_tls_link}"
        CACHE INTERNAL "the TLS libraries a generated unit must link, or empty")
    string(REPLACE ";" "$<SEMICOLON>" _velo_tls_list "${_velo_tls_items}")
    set(VELO_TLS_LINK_LIST "${_velo_tls_list}"
        CACHE INTERNAL "VELO_TLS_LINK for a `;`-separated tool argument")
    # PUBLIC, for the same reason VELO_LANG_HAVE_CBLAS is: main_emit.c's
    # --link-libs row and the unit test that pins the step codes both read it,
    # and they are not in this target.
    target_compile_definitions(velo_lib PUBLIC VELO_LIB_HAVE_TLS=1)
    message(STATUS "velo: OpenSSL found (${OPENSSL_VERSION}) — the `tls` "
                   "standard module's tests will run")
else()
    set(VELO_HAVE_TLS 0 CACHE INTERNAL "the tls module's cases can run")
    set(VELO_TLS_LINK "" CACHE INTERNAL
        "the TLS libraries a generated unit must link, or empty")
    set(VELO_TLS_LINK_LIST "" CACHE INTERNAL
        "VELO_TLS_LINK for a `;`-separated tool argument")
    message(STATUS "velo: OpenSSL not found — the `tls` standard module builds "
                   "but answers not-supported, and its tests will skip")
endif()

# --- Layer 2b: domain.velo language front-end -------------------------------
# --- The `velo --new` templates ---------------------------------------------
# templates/new/<template>/ and docs/velo-for-agents.md are embedded into the
# tool (velo_apps, scaffold.c) as an X-macro file table, re-generated on every
# build for the reason the stdlib's is (the file SET goes stale, not only
# contents) and written only on a real change.
set(VELO_SCAFFOLD_INC "${CMAKE_CURRENT_BINARY_DIR}/velo_scaffold_files.inc")
add_custom_target(velo_scaffold_embed
    COMMAND ${CMAKE_COMMAND}
            -DVELO_TEMPLATES_DIR=${CMAKE_SOURCE_DIR}/templates/new
            -DVELO_GUIDE_FILE=${CMAKE_SOURCE_DIR}/docs/velo-for-agents.md
            -DVELO_TEMPLATES_OUT=${VELO_SCAFFOLD_INC}
            -P ${CMAKE_SOURCE_DIR}/cmake/embed_templates.cmake
    BYPRODUCTS ${VELO_SCAFFOLD_INC}
    COMMENT "Embedding the velo --new templates"
    VERBATIM)

# --- The domain.velo standard library ---------------------------------------
# Each src/velo/lang/stdlib/*.velo is embedded into the binary as a C string
# (an X-macro row per module) that stdlib.c expands into its lookup table. The
# modules stay real, editable velo source in the tree; embedding them is what
# lets `from math import sin` resolve with no install step and no search path.
#
# The generator runs on EVERY build rather than hanging off an OUTPUT with a
# dependency list, because the thing that goes stale is the module SET, not just
# each file's contents: a .inc that is newer than the surviving .velo files is
# "up to date" by any mtime rule, so a deleted or renamed module would stay
# embedded and importable until someone cleaned the build. Re-globbing every
# time is the only cheap way to be right. It costs one small cmake -P; the
# script writes the .inc only when the content actually changed, so nothing
# downstream recompiles on a no-op build.
set(VELO_STDLIB_INC "${CMAKE_CURRENT_BINARY_DIR}/velo_stdlib_modules.inc")
# Touched on every build: tools/landq.sh judges the stdlib sources against it
# (the .inc above keeps its mtime when a source was touched but not changed).
set(VELO_STDLIB_STAMP "${CMAKE_CURRENT_BINARY_DIR}/velo_stdlib.stamp")
add_custom_target(velo_stdlib_embed
    COMMAND ${CMAKE_COMMAND}
            -DVELO_STDLIB_DIR=${CMAKE_CURRENT_SOURCE_DIR}/velo/lang/stdlib
            -DVELO_STDLIB_OUT=${VELO_STDLIB_INC}
            -P ${CMAKE_SOURCE_DIR}/cmake/embed_velo.cmake
    COMMAND ${CMAKE_COMMAND} -E touch ${VELO_STDLIB_STAMP}
    BYPRODUCTS ${VELO_STDLIB_INC} ${VELO_STDLIB_STAMP}
    COMMENT "Embedding the domain.velo standard library"
    VERBATIM)

# THE LANGUAGE RUNTIME: every object of velo_lang an emitted program links, as
# measured by tools/runtime_census.py over the whole corpus (gen_trace.c is the
# `--emit-c --trace-gen` build's). The boundary is
# recorded in docs/dev/architecture-layers.md and pinned by the
# runtime_link_boundary gate: nothing here may reach the compiler above it.
add_library(velo_lang_rt STATIC
            velo/lang/bytesconv.c
            velo/lang/cg_engine.c
            velo/lang/cgdomain.c
            velo/lang/command_ctx.c
            velo/lang/coop_tick.c
            velo/lang/par_fill.c
            velo/lang/debuglang.c
            velo/lang/crossnote.c
            velo/lang/fault_print.c
            velo/lang/file.c
            velo/lang/formatlang.c
            velo/lang/fslang.c
            velo/lang/future_pool.c
            velo/lang/gen_trace.c
            velo/lang/lexer_line.c
            velo/lang/logginglang.c
            velo/lang/mangle_reserved.c
            velo/lang/mathlang.c
            velo/lang/regexlang.c
            velo/lang/csvscan.c
            velo/lang/zliblang.c
            velo/lang/sodiumlang.c
            velo/lang/sodiumlang_derive.c
            velo/lang/sodiumlang_hash.c
            velo/lang/sodiumlang_stream.c
            velo/lang/hashliblang.c
            velo/lang/imagelang.c
            velo/lang/pathlang.c
            velo/lang/handle_move.c
            velo/lang/print_stream.c
            velo/lang/region_pool.c
            velo/lang/reqchan.c
            velo/lang/served.c
            velo/lang/shared_coll.c
            velo/lang/socket.c
            velo/lang/sqlite3lang.c
            velo/lang/oslang.c
            velo/lang/simlang.c
            velo/lang/subprocesslang.c
            velo/lang/syslang.c
            velo/lang/tensoraccel.c
            velo/lang/tlslang.c
            velo/lang/token.c
            velo/lang/trap.c
            velo/lang/tzlang.c
            velo/lang/velolang.c)
target_link_libraries(velo_lang_rt PUBLIC velo_lib)
# The ONE CMake copy of the archive list a generated program links, as a path
# list for a compile definition (ARGS, quoted: a build directory may hold a
# space) and for a `;`-separated tool argument (LIST).
# tools/runtime_archives.sh is the shell copy. CACHE INTERNAL because the
# tests and bench directories are siblings of this one.
velo_c_quoted_args(_velo_archives_args "$<TARGET_FILE:velo_lang_rt>"
                   "$<TARGET_FILE:velo_lib>" "$<TARGET_FILE:velo_core>")
set(VELO_RUNTIME_ARCHIVES_ARGS "${_velo_archives_args}"
    CACHE INTERNAL "the runtime archives, each quoted, space-separated")
set(VELO_RUNTIME_ARCHIVES_LIST
    "$<TARGET_FILE:velo_lang_rt>$<SEMICOLON>$<TARGET_FILE:velo_lib>$<SEMICOLON>$<TARGET_FILE:velo_core>"
    CACHE INTERNAL "the runtime archives, `;`-separated")
# libm on POSIX/MinGW, for these objects and for every emitted program; MSVC's
# CRT has it built in and provides no separate 'm' library.
if(NOT MSVC)
    target_link_libraries(velo_lang_rt PUBLIC m)
endif()

# The compiler for the surface language (see docs/lang/). The lexer drives the
# regex scanner from velo_lib; later phases lower the AST onto core's tasks.
# Sits above lib (uses regex) and points strictly downward.
add_library(velo_lang STATIC
            velo/lang/stdlib.c
            velo/lang/diag.c
            velo/lang/checkstats.c
            velo/lang/type.c
            velo/lang/mangle.c
            velo/lang/lexer.c
            velo/lang/ast.c
            velo/lang/ast_bind.c
            velo/lang/ast_module.c
            velo/lang/ast_imports.c
            velo/lang/ast_fold.c
            velo/lang/ast_assert.c
            velo/lang/builtin_names.c
            velo/lang/astvalue.c
            velo/lang/astvalue_reflect.c
            velo/lang/astvalue_reify.c
            velo/lang/parser.c
            velo/lang/parser_decl.c
            velo/lang/parser_expr.c
            velo/lang/parser_fstring.c
            velo/lang/parser_pattern.c
            velo/lang/parser_select.c
            velo/lang/parser_stmt.c
            velo/lang/parser_assert.c
            velo/lang/parser_type.c
            velo/lang/array.c
            velo/lang/list.c
            velo/lang/struct.c
            velo/lang/dict.c
            velo/lang/slot.c
            velo/lang/set.c
            velo/lang/chan.c
            velo/lang/range.c
            velo/lang/closure.c
            velo/lang/string.c
            velo/lang/native.c
            velo/lang/native_io.c
            velo/lang/native_list.c
            velo/lang/native_setops.c
            velo/lang/native_math.c
            velo/lang/native_path.c
            velo/lang/native_secrets.c
            velo/lang/native_sys.c
            velo/lang/native_signals.c
            velo/lang/native_os.c
            velo/lang/native_sim.c
            velo/lang/native_subprocess.c
            velo/lang/native_fs.c
            velo/lang/native_bytesconv.c
            velo/lang/native_tz.c
            velo/lang/native_regex.c
            velo/lang/native_csv.c
            velo/lang/native_zlib.c
            velo/lang/native_sodium.c
            velo/lang/native_hashlib.c
            velo/lang/native_image.c
            velo/lang/native_debug.c
            velo/lang/front_stack.c
            velo/lang/vmdebug.c
            velo/lang/bytecode_ops.c
            velo/lang/scope_mark.c
            velo/lang/escape.c
            velo/lang/escape_builtins.c
            velo/lang/escape_callee.c
            velo/lang/escape_carry.c
            velo/lang/escape_flow.c
            velo/lang/escape_mints.c
            velo/lang/escape_region.c
            velo/lang/escape_spawn.c
            velo/lang/escape_trace.c
            velo/lang/placement.c
            velo/lang/uses.c
            velo/lang/facts.c
            velo/lang/cancel_plan.c
            velo/lang/nopark_plan.c
            velo/lang/capture_plan.c
            velo/lang/chan_bind_plan.c
            velo/lang/recursion_plan.c
            velo/lang/file_park_plan.c
            velo/lang/exit_plan.c
            velo/lang/fault_plan.c
            velo/lang/gen_plan.c
            velo/lang/crossing.c
            velo/lang/bytecode_dump.c
            velo/lang/typecheck.c
            velo/lang/typecheck_record.c
            velo/lang/typecheck_audit.c
            velo/lang/typecheck_types.c
            velo/lang/typecheck_types_diag.c
            velo/lang/typecheck_types_lookup.c
            velo/lang/typecheck_types_proto.c
            velo/lang/typecheck_annot.c
            velo/lang/typecheck_annot_reach.c
            velo/lang/typecheck_annot_subst.c
            velo/lang/typecheck_sym.c
            velo/lang/typecheck_sig.c
            velo/lang/typecheck_sig_inst.c
            velo/lang/typecheck_sig_call.c
            velo/lang/typecheck_call.c
            velo/lang/typecheck_call_tensor.c
            velo/lang/typecheck_call_tensor_nn.c
            velo/lang/typecheck_call_bytesconv.c
            velo/lang/typecheck_call_method.c
            velo/lang/typecheck_call_builtin.c
            velo/lang/typecheck_call_keyed.c
            velo/lang/typecheck_set_bulk.c
            velo/lang/typecheck_expr.c
            velo/lang/typecheck_expr_ops.c
            velo/lang/typecheck_expr_literal.c
            velo/lang/typecheck_expr_errors.c
            velo/lang/typecheck_stmt.c
            velo/lang/typecheck_stmt_assign.c
            velo/lang/typecheck_stmt_pattern.c
            velo/lang/typecheck_assert.c
            velo/lang/typecheck_stmt_flow.c
            velo/lang/typecheck_stmt_loop.c
            velo/lang/typecheck_shared.c
            velo/lang/typecheck_served.c
            velo/lang/typecheck_macro.c
            velo/lang/typecheck_macro_item.c
            velo/lang/typecheck_macro_procedural.c
            velo/lang/typecheck_meta.c
            velo/lang/typecheck_meta_fold.c
            velo/lang/typecheck_decl.c
            velo/lang/typecheck_decl_extern.c
            velo/lang/typecheck_decl_struct.c
            velo/lang/typecheck_decl_task.c
            velo/lang/typecheck_defer.c
            velo/lang/typecheck_place.c
            velo/lang/typecheck_reach.c
            velo/lang/typecheck_touches.c
            velo/lang/typecheck_par_verdict.c
            velo/lang/typecheck_rx.c
            velo/lang/typecheck_tlsctx.c
            velo/lang/typecheck_txn.c
            velo/lang/typecheck_rmw.c
            velo/lang/typecheck_handlemove.c
            velo/lang/typecheck_dunder.c
            velo/lang/typecheck_effects.c
            velo/lang/typecheck_limits.c
            velo/lang/typecheck_derive.c
            velo/lang/typecheck_derive_enum_of.c
            velo/lang/typecheck_mock.c
            velo/lang/typecheck_class.c
            velo/lang/typecheck_derive_json.c
            velo/lang/typecheck_derive_toml.c
            velo/lang/typecheck_derive_csv.c
            velo/lang/typecheck_derive_tpl.c
            velo/lang/typecheck_input.c
            velo/lang/typecheck_format.c
            velo/lang/typecheck_derive_iter.c
            velo/lang/typecheck_derive_acomp.c
            velo/lang/typecheck_derive_par.c
            velo/lang/typecheck_derive_pfor.c
            velo/lang/typecheck_derive_refine.c
            velo/lang/typecheck_accrec.c
            velo/lang/typecheck_rewrite.c
            velo/lang/typecheck_slicerec.c
            velo/lang/typecheck_tailcall.c
            velo/lang/typecheck_optional.c
            velo/lang/typecheck_flow.c
            velo/lang/typecheck_frozen.c
            velo/lang/typecheck_frozen_door.c
            velo/lang/typecheck_frozen_borrow.c
            velo/lang/typecheck_frozen_generic.c
            velo/lang/ast_verify.c
            velo/lang/ast_roundtrip.c
            velo/lang/passes/opaque_census.gen.c
            velo/lang/exportvalue.c
            velo/lang/meta.c
            velo/lang/meta_test_facts.c
            velo/lang/param.c
            velo/lang/compiler.c
            velo/lang/compiler_desc.c
            velo/lang/compiler_emit.c
            velo/lang/compiler_exit.c
            velo/lang/compiler_expr.c
            velo/lang/compiler_expr_call.c
            velo/lang/compiler_expr_core.c
            velo/lang/compiler_bytesconv.c
            velo/lang/compiler_locals.c
            velo/lang/compiler_stmt.c
            velo/lang/compiler_shared.c
            velo/lang/shared_lower.c
            velo/lang/set_bulk.c
            velo/lang/extern_ffi.c
            velo/lang/extern_plan.c
            velo/lang/loader.c
            velo/lang/loader_prelude.c
            velo/lang/prelude_select.c
            velo/lang/prelude_tokens.c
            velo/lang/prelude_tokens.gen.c
            velo/lang/query.c
            velo/lang/query_outline.c
            velo/lang/query_slice.c
            velo/lang/query_facts.c
            velo/lang/query_match.c
            velo/lang/query_scan.c
            velo/lang/query_uses.c
            velo/lang/prune.c
            velo/lang/vm.c
            velo/lang/vm_kinds.c
            velo/lang/vm_kinds_lane.c
            velo/lang/codegen_cx.c
            velo/lang/codegen_reserved.c
            velo/lang/codegen_spine.c
            velo/lang/codegen_alloc.c
            velo/lang/codegen_gate.c
            velo/lang/codegen_gate_call.c
            velo/lang/codegen_gate_pattern.c
            velo/lang/codegen_gate_tryprop.c
            velo/lang/codegen_gate_spawn.c
            velo/lang/codegen_gate_domain.c
            velo/lang/codegen_gate_park.c
            velo/lang/codegen_gate_stmt.c
            velo/lang/codegen_gate_escape.c
            velo/lang/codegen_async.c
            velo/lang/codegen_async_census.c
            velo/lang/codegen_async_run.c
            velo/lang/codegen_async_top.c
            velo/lang/codegen_async_domain.c
            velo/lang/codegen_async_spawn.c
            velo/lang/codegen_async_fulfill.c
            velo/lang/codegen_async_park.c
            velo/lang/codegen_async_await.c
            velo/lang/codegen_async_net.c
            velo/lang/codegen_async_branch.c
            velo/lang/codegen_async_loop.c
            velo/lang/codegen_async_gen.c
            velo/lang/codegen_gen_trace.c
            velo/lang/codegen_cross.c
            velo/lang/codegen_copy.c
            velo/lang/codegen_park_hoist.c
            velo/lang/codegen_par.c
            velo/lang/codegen_seq.c
            velo/lang/codegen_eq.c
            velo/lang/codegen_optional.c
            velo/lang/codegen_eq_nest.c
            velo/lang/codegen_eq_tuple.c
            velo/lang/codegen_ctype.c
            velo/lang/codegen_stmt.c
            velo/lang/codegen_stmt_match.c
            velo/lang/codegen_stmt_exit.c
            velo/lang/codegen_stmt_lower.c
            velo/lang/codegen_stmt_expr.c
            velo/lang/codegen_stmt_fuse.c
            velo/lang/codegen_served.c
            velo/lang/codegen_shared.c
            velo/lang/codegen_task.c
            velo/lang/codegen_struct.c
            velo/lang/codegen_struct_keyed.c
            velo/lang/codegen_composite_keyed.c
            velo/lang/codegen_struct_closure.c
            velo/lang/codegen_struct_proto.c
            velo/lang/codegen_export.c
            velo/lang/codegen_export_convert.c
            velo/lang/codegen_export_wrap.c
            velo/lang/codegen_program.c
            velo/lang/codegen_module.c
            velo/lang/codegen_gc.c
            velo/lang/section_gc.c
            velo/lang/scratch_file.c
            velo/lang/codegen.c
            velo/lang/codegen_names.c
            velo/lang/codegen_borrow.c
            velo/lang/codegen_borrow_alias.c
            velo/lang/codegen_decline.c
            velo/lang/codegen_classify.c
            velo/lang/codegen_classify_call.c
            velo/lang/codegen_classify_await.c
            velo/lang/codegen_types.c
            velo/lang/codegen_types_closure.c
            velo/lang/codegen_types_ctype.c
            velo/lang/codegen_types_frame.c
            velo/lang/codegen_native.c
            velo/lang/codegen_native_boundary.c
            velo/lang/codegen_native_graph.c
            velo/lang/codegen_refusal_walk.c
            velo/lang/codegen_feature.c
            velo/lang/codegen_feature_spawn.c
            velo/lang/codegen_extern.c
            velo/lang/codegen_render.c
            velo/lang/codegen_render_desc.c
            velo/lang/codegen_expr.c
            velo/lang/codegen_expr_aggregate.c
            velo/lang/codegen_expr_binary.c
            velo/lang/codegen_expr_builtin.c
            velo/lang/codegen_expr_keyed.c
            velo/lang/codegen_expr_call.c
            velo/lang/codegen_expr_net.c
            velo/lang/codegen_expr_tensor.c)
# THE FIRST COMPILER PASS WRITTEN IN VELO (gitea #351, docs/lang/passes.md):
# velo/lang/passes/opaque_census.gen.c is opaque_census.velo compiled with
# `--emit-lib`, CHECKED IN with its .gen.h because the compiler needs this
# unit to compile anything, so a build-time emit would need a stage 0
# (docs/two-stage-build.md, "Stays checked in"). It is freshness-gated by
# `passes_generated_fresh` (tools/check_gen_fresh.sh, which is handed
# this directory too); ast_roundtrip.c calls its one export. It is machine
# output, so it carries -fwrapv like every emitted unit (a belt: a domain
# `int` wraps through the int_ops.h helpers).
if(NOT MSVC)
    set_source_files_properties(velo/lang/passes/opaque_census.gen.c
                                PROPERTIES COMPILE_OPTIONS -fwrapv)
endif()
# Target-level ordering so the .inc exists before stdlib.c compiles. The
# recompile-when-it-changes edge needs no declaring: stdlib.c #includes the
# .inc, so the compiler's own depfile carries it.
add_dependencies(velo_lang velo_stdlib_embed)
# The VM's dispatcher (gitea #410 S3; vm.c's dispatch-switch comment):
#   switch  (default) the ISO C11 reference, the only one on MSVC and on a
#           non-GNU compiler;
#   goto    computed goto (labels as values, threaded), GCC/clang only.
# OPT-IN, not auto (DEC-410-S3-1): measured on GCC 15 Release it was 1-5%
# faster on dispatch-bound programs and within run-to-run noise across
# bench_lang_eval (geomean 0.986), which is not the clear win that would
# justify a second default dispatcher on GCC/clang builds only.
set(VELO_VM_DISPATCH "switch" CACHE STRING
    "VM dispatcher: switch (ISO C, default) or goto (GCC/clang computed goto)")
set_property(CACHE VELO_VM_DISPATCH PROPERTY STRINGS switch goto)
set(VELO_VM_GOTO_CC FALSE)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang" AND NOT MSVC)
    set(VELO_VM_GOTO_CC TRUE)
endif()
if(VELO_VM_DISPATCH STREQUAL "goto")
    if(NOT VELO_VM_GOTO_CC)
        message(FATAL_ERROR
                "VELO_VM_DISPATCH=goto needs GCC or clang (labels as values)")
    endif()
    set(VELO_VM_COMPUTED_GOTO 1)
elseif(VELO_VM_DISPATCH STREQUAL "switch")
    set(VELO_VM_COMPUTED_GOTO 0)
else()
    message(FATAL_ERROR "VELO_VM_DISPATCH must be switch or goto "
                        "(got '${VELO_VM_DISPATCH}')")
endif()
set_source_files_properties(velo/lang/vm.c PROPERTIES COMPILE_DEFINITIONS
                            VELO_VM_COMPUTED_GOTO=${VELO_VM_COMPUTED_GOTO})
# The goto dispatcher's drift guard (vm_goto_check.c): on a switch build with
# a GCC/clang compiler, compile vm.c a second time with the goto dispatcher,
# so an opcode without an instruction body fails the BUILD (an undefined
# label) rather than surfacing as a run-time "bad opcode". Never linked.
if(VELO_VM_GOTO_CC AND NOT VELO_VM_COMPUTED_GOTO)
    add_library(velo_vm_goto_check OBJECT velo/lang/vm_goto_check.c)
    target_include_directories(velo_vm_goto_check PRIVATE
        $<TARGET_PROPERTY:velo_lang,INCLUDE_DIRECTORIES>)
    target_compile_definitions(velo_vm_goto_check PRIVATE
        $<TARGET_PROPERTY:velo_lang,COMPILE_DEFINITIONS>)
    # velo_lang's options, -Wpedantic and the strict -Werror set included
    # (they are added further down; the generator expression reads them at
    # generate time).
    target_compile_options(velo_vm_goto_check PRIVATE
        $<TARGET_PROPERTY:velo_lang,COMPILE_OPTIONS>)
    # The runtime's usage requirements (imported include dirs such as OpenSSL's),
    # which the property copies above do not carry.
    target_link_libraries(velo_vm_goto_check PRIVATE velo_lang_rt)
    add_dependencies(velo_vm_goto_check velo_lang)
    # VM_NEXT has a second spelling under NDEBUG (a direct threaded jump);
    # a non-NDEBUG build never compiles it, so compile it here too.
    if(NOT CMAKE_BUILD_TYPE MATCHES "^(Release|MinSizeRel|RelWithDebInfo)$")
        add_library(velo_vm_goto_check_ndebug OBJECT
                    velo/lang/vm_goto_check_ndebug.c)
        target_include_directories(velo_vm_goto_check_ndebug PRIVATE
            $<TARGET_PROPERTY:velo_lang,INCLUDE_DIRECTORIES>)
        target_compile_definitions(velo_vm_goto_check_ndebug PRIVATE
            $<TARGET_PROPERTY:velo_lang,COMPILE_DEFINITIONS>)
        target_compile_options(velo_vm_goto_check_ndebug PRIVATE
            $<TARGET_PROPERTY:velo_lang,COMPILE_OPTIONS>)
        target_link_libraries(velo_vm_goto_check_ndebug PRIVATE velo_lang_rt)
        add_dependencies(velo_vm_goto_check_ndebug velo_lang)
    endif()
endif()
target_include_directories(velo_lang PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(velo_lang PUBLIC velo_lang_rt)

# --- @extern C FFI (optional): the bytecode VM calls C symbols via libffi ----
# When libffi is present, VELO_LANG_HAVE_FFI is defined and extern_ffi.c does the
# dlopen + ffi_call; without it the VM cleanly refuses an @extern program (the C
# backend still lowers one — codegen needs no libffi). Opt out with
# -DVELO_EXTERN=OFF.
option(VELO_EXTERN "Enable @extern C FFI in the bytecode VM (needs libffi)" ON)
if(VELO_EXTERN)
    find_library(FFI_LIBRARY NAMES ffi)
    # PATH_SUFFIXES: the macOS SDK keeps the header at <ffi/ffi.h>.
    find_path(FFI_INCLUDE_DIR NAMES ffi.h PATH_SUFFIXES ffi)
    if(FFI_LIBRARY)
        target_link_libraries(velo_lang PUBLIC ${FFI_LIBRARY})
        if(FFI_INCLUDE_DIR)
            target_include_directories(velo_lang PRIVATE ${FFI_INCLUDE_DIR})
        endif()
        # PUBLIC so tests can gate their FFI-dependent cases on it too.
        target_compile_definitions(velo_lang PUBLIC VELO_LANG_HAVE_FFI=1)
        message(STATUS "velo: @extern C FFI enabled (${FFI_LIBRARY})")
    else()
        message(STATUS "velo: libffi not found — the VM cannot call C, so the "
                       "`math` standard module is C-backend-only on this build")
    endif()
endif()
# The black-box system tests skip their FFI-dependent cases on such a build (the
# VM cannot run `math`), so the decision has to reach tests/system/. CACHE
# INTERNAL because that is a sibling directory, not a child of this one.
if(VELO_EXTERN AND FFI_LIBRARY)
    set(VELO_HAVE_FFI 1 CACHE INTERNAL "the VM can call C (libffi was found)")
else()
    set(VELO_HAVE_FFI 0 CACHE INTERNAL "the VM can call C (libffi was found)")
endif()

# sqlite3 is an OPTIONAL system library the `sqlite3` standard module binds
# through `@extern`. velo itself never links it — the VM dlopens it through the
# `lib="sqlite3"` alias, and the C backend emits a direct call and leaves it to
# the user's linker. Detected ONLY so the test suites can SKIP the cases that
# need it: a machine without sqlite3 is a supported configuration, exactly as a
# machine without libffi is, and a suite that fails there is reporting the
# environment rather than the code.
find_library(SQLITE3_LIBRARY NAMES sqlite3)
find_path(SQLITE3_INCLUDE_DIR NAMES sqlite3.h)
if(SQLITE3_LIBRARY AND SQLITE3_INCLUDE_DIR)
    set(VELO_HAVE_SQLITE3 1 CACHE INTERNAL "the sqlite3 module's cases can run")
    message(STATUS "velo: sqlite3 found (${SQLITE3_LIBRARY}) — its module's "
                   "tests will run")
else()
    set(VELO_HAVE_SQLITE3 0 CACHE INTERNAL "the sqlite3 module's cases can run")
    message(STATUS "velo: sqlite3 not found — the `sqlite3` standard module's "
                   "tests will skip (the module itself still builds)")
endif()

# CUDA (gitea #426, DEC-CUDA-6 (a)): the driver library (libcuda, shipped with
# the NVIDIA driver), NVRTC (libnvrtc, the toolkit's run-time compiler) and
# <cuda.h>/<nvrtc.h> -- the `cuda` standard module binds them through
# `@extern`, so velo itself links NONE of them (the sqlite3 posture exactly).
# Detected ONLY so the suites can SKIP: the native CUDA rows need the headers
# and the libraries to link the emitted C, and a machine without them (the
# travel box, the MinGW cross build) is a supported configuration. A build
# option never changes a program's answer; the program's OWN run-time probe
# (`cuda.is_available()`: library presence, then cuInit and a device count) is
# what turns "no usable GPU" into exit 77 on either backend. NVRTC lives in
# the toolkit's lib64 (lib/x64 on Windows), off the default link path: the
# HINTS are the toolkit roots, and `velo --link-libs` prints the matching -L
# (dynlib.c's library-directory row). The roots, first match wins: the
# installer's CUDA_PATH (set on Windows, often by hand elsewhere), then on
# Windows every toolkit under the default install root, newest first, then the
# conventional POSIX prefix. On Windows the driver's import library cuda.lib
# ships in the toolkit too, so all three come from one root there.
set(_velo_cuda_roots "")
if(DEFINED ENV{CUDA_PATH})
    file(TO_CMAKE_PATH "$ENV{CUDA_PATH}" _velo_cuda_env)
    list(APPEND _velo_cuda_roots "${_velo_cuda_env}")
endif()
if(WIN32 AND DEFINED ENV{ProgramFiles})
    file(TO_CMAKE_PATH "$ENV{ProgramFiles}" _velo_progfiles)
    file(GLOB _velo_cuda_win LIST_DIRECTORIES true
         "${_velo_progfiles}/NVIDIA GPU Computing Toolkit/CUDA/v*")
    list(SORT _velo_cuda_win COMPARE NATURAL ORDER DESCENDING)
    list(APPEND _velo_cuda_roots ${_velo_cuda_win})
endif()
list(APPEND _velo_cuda_roots /usr/local/cuda)
find_library(CUDA_DRIVER_LIBRARY NAMES cuda HINTS ${_velo_cuda_roots}
             PATH_SUFFIXES lib/x64)
find_library(CUDA_NVRTC_LIBRARY NAMES nvrtc HINTS ${_velo_cuda_roots}
             PATH_SUFFIXES lib64 targets/x86_64-linux/lib lib/x64)
find_path(CUDA_INCLUDE_DIR NAMES cuda.h nvrtc.h HINTS ${_velo_cuda_roots}
          PATH_SUFFIXES include)
if(CUDA_DRIVER_LIBRARY AND CUDA_NVRTC_LIBRARY AND CUDA_INCLUDE_DIR)
    set(VELO_HAVE_CUDA 1 CACHE INTERNAL "the cuda module's native rows can run")
    message(STATUS "velo: CUDA found (${CUDA_DRIVER_LIBRARY}, "
                   "${CUDA_NVRTC_LIBRARY}) -- its module's native rows will run")
else()
    set(VELO_HAVE_CUDA 0 CACHE INTERNAL "the cuda module's native rows can run")
    message(STATUS "velo: CUDA not found -- the `cuda` standard module's rows "
                   "will skip (the module itself still builds)")
endif()

# OpenCL (gitea #1698): the Khronos ICD loader (libOpenCL / OpenCL.lib) and
# <CL/cl.h>, which the `gpu.opencl` standard module binds through `@extern`;
# velo links neither (CUDA's posture above, its toolkit roots searched too:
# on Windows the CUDA toolkit ships include/CL and lib/x64/OpenCL.lib, and
# Linux has them from the distro's opencl-headers + ocl-icd-opencl-dev).
# Detected ONLY so the suites can skip; `opencl.is_available()` is what turns
# "no platform or device" into exit 77 at run time.
find_library(OPENCL_LIBRARY NAMES OpenCL HINTS ${_velo_cuda_roots}
             PATH_SUFFIXES lib/x64)
find_path(OPENCL_INCLUDE_DIR NAMES CL/cl.h HINTS ${_velo_cuda_roots}
          PATH_SUFFIXES include)
if(OPENCL_LIBRARY AND OPENCL_INCLUDE_DIR)
    set(VELO_HAVE_OPENCL 1 CACHE INTERNAL
        "the gpu.opencl module's native rows can run")
    message(STATUS "velo: OpenCL found (${OPENCL_LIBRARY}) -- its module's "
                   "native rows will run")
else()
    set(VELO_HAVE_OPENCL 0 CACHE INTERNAL
        "the gpu.opencl module's native rows can run")
    message(STATUS "velo: OpenCL not found -- the `gpu.opencl` standard "
                   "module's rows will skip (the module itself still builds)")
endif()

# CBLAS/OpenBLAS: the tensor kernels' delegation seam (T6-2, DEC-T6-4(a)).
#
# THE POSTURE DIFFERS FROM sqlite3's ABOVE IN ONE WAY THAT MATTERS, and it is
# the reason this block is not just a third copy: velo DOES link this one.
# sqlite3 is bound by a velo program's `@extern`, so velo never touches it and
# detection exists only so suites can skip; here the delegate lives in velo's
# own C (src/velo/lang/tensoraccel.c), so the library is linked into
# velo_lang_rt — and therefore into every program the C backend emits, which
# links velo_lang_rt. That is what DEC-T6-5(a) is about: `--link-libs` gains a row for
# the RUNTIME's optional dependencies, since no program's `@extern` names this
# one. See run_link_libs in src/velo/main_emit.c.
#
# What stays identical is the supported-configuration rule: a machine with no
# CBLAS builds and runs everything, on the always-present pure-C core, with
# bit-identical answers — the delegate is only ever an instruction change (see
# tensoraccel.c). `NAMES openblas cblas blas` in that order: OpenBLAS ships the
# CBLAS interface in its own archive, reference BLAS splits it into a separate
# libcblas, and libblas is the distribution's alternatives symlink.
#
# OFF BY DEFAULT (SUPERSEDED 2026-09-04 — see the AUTO-DETECT note below), AND
# THE REASON WAS A MEASUREMENT RATHER THAN CAUTION — `VELO_ARCH_POPCNT`'s
# posture exactly, for a different resource. A threaded OpenBLAS RESERVES ITS
# BUFFER POOL IN AN ELF CONSTRUCTOR, before `main`, sized to the machine's core
# count: MEASURED on the 32-thread box, `velo` linked against Debian's
# libopenblas needs MORE THAN 4 GiB OF ADDRESS SPACE to start, and dies with
# "OpenBLAS error: Memory allocation still failed after 10 retries" below
# that. It is address space, not memory — peak RSS is unchanged at 85 MB — but
# every harness in this tree caps velo with `ulimit -v` (RLIMIT_AS),
# tools/parity.sh at 2048 MB, so linking this eagerly made EVERY velo
# invocation fail there, including programs with no tensor in them. Measured
# with `examples/ack.velo`: exit 1 under the cap. This history stays here
# because it is still true of the CBLAS library itself — it is the reason the
# auto-detect ruling below was gated on the cage migration, not a reason that
# has gone away.
#
# THE HARNESS CAPS NO LONGER HAVE TO BE RAISED FOR IT. The cage migration
# (ruled 2026-09-03, T6-2 note) moved every sweep gate, both parity scripts,
# the system runner and both generated-program harnesses from `ulimit -v` to
# the cgroup's MemoryMax, which counts RSS — so the pre-`main` reservation is
# free and the same 2 GiB still bounds a runaway. `VELO_PARITY_MEM_MB=8192` is
# no longer needed; the default 2048 works.
#
# AUTO-DETECT, RULED 2026-09-04 (docs/tensor-design.md DEC-T6-4-2, option (c),
# the follow-on to (a)'s pool pin once the pin had run `-j16` clean five times
# — it did, see the T6-4-2 note's "THE 5/5 GATE RE-ROLL"). The default is now
# ON: a fresh configure LINKS CBLAS whenever `find_library` succeeds, and
# builds the always-present pure-C core when it does not — the same
# supported-configuration rule as before, just with the common case no longer
# spelled out by hand.
#
# THE IDIOM, AND WHY IT MATCHES THE TREE'S OWN PRECEDENT RATHER THAN INVENTING
# ONE. Census before choosing: sqlite3 above has no CMake option at all — it
# is `@extern`-bound, velo never links it, and detection exists only so test
# suites can skip — so it cannot be the literal template for a dependency velo
# itself links. `VELO_EXTERN` (libffi, just above sqlite3 in this file) is the
# real match: a plain `option(... ON)`, tried with `find_library` only because
# the option is not OFF, and a MISS degrades gracefully to a smaller feature
# surface (`VELO_HAVE_FFI=0`, the VM's `@extern` unavailable) rather than a
# hard failure. A tri-state AUTO/ON/OFF cache variable was considered — a
# plain bool option cannot itself distinguish "auto-detected ON" from
# "explicitly requested ON" — and rejected: nothing downstream (the `--link-
# libs` row, the pin, any test) needs to tell those apart, both already print
# their own STATUS line at configure time, and a tri-state would be a second
# idiom in a file that has one for exactly this shape. So `VELO_TENSOR_ACCEL`
# now takes `VELO_EXTERN`'s shape verbatim, default flipped to ON: the option
# means "try", `VELO_HAVE_CBLAS` (below) is the actual state, and `-DVELO_
# TENSOR_ACCEL=OFF` skips `find_library` entirely — still a fully working
# opt-out, unchanged from before. Explicit `-DVELO_TENSOR_ACCEL=ON` is also
# unchanged: it was always just "try", and a miss was always a STATUS message
# and the pure-C core, never a configure failure.
#
# CACHE SEMANTICS — READ THIS BEFORE ASSUMING AN EXISTING BUILD DIR PICKED UP
# CBLAS. `option()` only sets a cache variable's value the FIRST time CMake
# configures a build directory; an already-configured `build/` keeps whatever
# `VELO_TENSOR_ACCEL` it was configured with (OFF, if it predates this
# ruling), and this default change does nothing to it. To pick up the new
# default on an existing clone, either delete the cache variable
# (`cmake -B build -UVELO_TENSOR_ACCEL`) and reconfigure, or wipe the whole
# `build/` directory and reconfigure from scratch — both re-run `option()`
# fresh and it evaluates to ON wherever CBLAS is present. Setting it
# explicitly (`-DVELO_TENSOR_ACCEL=ON` or `=OFF`) always overrides the
# default on any configure, cached or fresh, same as any other CMake option.
option(VELO_TENSOR_ACCEL
       "Delegate bit-exact tensor kernels to CBLAS when it is present" ON)
if(VELO_TENSOR_ACCEL)
    find_library(CBLAS_LIBRARY NAMES openblas cblas blas)
    # PATH_SUFFIXES: vcpkg's (and Fedora's) OpenBLAS keeps the header at
    # <openblas/cblas.h>.
    find_path(CBLAS_INCLUDE_DIR NAMES cblas.h PATH_SUFFIXES openblas)
endif()
if(VELO_TENSOR_ACCEL AND CBLAS_LIBRARY AND CBLAS_INCLUDE_DIR)
    set(VELO_HAVE_CBLAS 1 CACHE INTERNAL "the tensor kernels have a delegate")
    # The `-l` NAME, derived from the found path rather than from the NAMES
    # list above: which candidate matched is exactly what a second list would
    # have to guess. `libopenblas.so` -> `libopenblas` -> `openblas`.
    get_filename_component(VELO_CBLAS_NAME_RAW "${CBLAS_LIBRARY}" NAME_WE)
    string(REGEX REPLACE "^lib" "" VELO_CBLAS_NAME_RAW
           "${VELO_CBLAS_NAME_RAW}")
    set(VELO_CBLAS_NAME "${VELO_CBLAS_NAME_RAW}" CACHE INTERNAL
        "the -l name of the CBLAS the emitted C must link")
    # The PATH, for the two gates that link a generated unit from a
    # CMake-built list instead of asking `--link-libs`. A separate variable
    # rather than CBLAS_LIBRARY itself because find_library leaves that at
    # `CBLAS_LIBRARY-NOTFOUND` when it fails, and a `;`-joined list has no way
    # to tell that apart from a library name.
    set(VELO_CBLAS_LINK "${CBLAS_LIBRARY}" CACHE INTERNAL
        "the CBLAS a generated unit must link, or empty")
    velo_c_quoted_args(_velo_cblas_args "${CBLAS_LIBRARY}")
    set(VELO_CBLAS_LINK_ARGS "${_velo_cblas_args}" CACHE INTERNAL
        "VELO_CBLAS_LINK quoted for a compile definition, or empty")
    message(STATUS "velo: CBLAS found (${CBLAS_LIBRARY}) — the tensor "
                   "kernels' elementwise ops delegate to it, and matmul "
                   "via a.matmul_accel(b)")
else()
    set(VELO_HAVE_CBLAS 0 CACHE INTERNAL "the tensor kernels have a delegate")
    set(VELO_CBLAS_NAME "" CACHE INTERNAL
        "the -l name of the CBLAS the emitted C must link")
    set(VELO_CBLAS_LINK "" CACHE INTERNAL
        "the CBLAS a generated unit must link, or empty")
    set(VELO_CBLAS_LINK_ARGS "" CACHE INTERNAL
        "VELO_CBLAS_LINK quoted for a compile definition, or empty")
    message(STATUS "velo: no CBLAS — the tensor kernels run their pure-C core "
                   "(the same answers, and every test still runs)")
endif()
if(VELO_HAVE_CBLAS)
    target_link_libraries(velo_lang_rt PUBLIC ${CBLAS_LIBRARY})
    # PRIVATE: tensoraccel.c is the ONE file that may include <cblas.h>, and
    # keeping the search path off the interface is what makes that structural
    # rather than a rule somebody has to remember.
    target_include_directories(velo_lang_rt PRIVATE ${CBLAS_INCLUDE_DIR})
    # PUBLIC so a test can gate its delegated-arm case on the same answer the
    # library was built with, the VELO_LANG_HAVE_FFI arrangement. The C-macro
    # spelling is VELO_LANG_HAVE_CBLAS, distinct from this CMake variable
    # (VELO_HAVE_CBLAS) — the same split VELO_HAVE_FFI/VELO_LANG_HAVE_FFI and
    # VELO_ARCH_POPCNT/VELO_BITOPS_ASSUME_POPCNT already use, so a `grep` for
    # the compile-time guard never lands on the build-system knob or vice
    # versa (--link-libs refinement, riding the T6-2 review nit).
    target_compile_definitions(velo_lang_rt PUBLIC VELO_LANG_HAVE_CBLAS=1)
    # Apple's CBLAS is Accelerate (the SDK's libcblas/libblas stubs, or the
    # framework itself): its F64 axpy is not bit-exact (tensoraccel.c). The
    # path stands in for that property; a Homebrew OpenBLAS does not match.
    if(APPLE AND CBLAS_LIBRARY MATCHES "(Accelerate|vecLib|\\.sdk/)")
        target_compile_definitions(velo_lang_rt PUBLIC
                                   VELO_LANG_CBLAS_ACCELERATE=1)
    endif()
endif()

# libpq, the same posture for the `pq` standard module (gitea #41): detected
# ONLY so the code-pin test and the suites can skip without it. The header
# lives under a `postgresql/` prefix on Debian-family boxes, hence the
# PATH_SUFFIXES. Homebrew installs libpq keg-only (off the default search
# paths), so on macOS its keg prefixes are searched too.
set(_velo_libpq_kegs "")
if(APPLE)
    set(_velo_libpq_kegs /opt/homebrew/opt/libpq /usr/local/opt/libpq)
endif()
find_library(LIBPQ_LIBRARY NAMES pq HINTS ${_velo_libpq_kegs}
             PATH_SUFFIXES lib)
find_path(LIBPQ_INCLUDE_DIR NAMES libpq-fe.h HINTS ${_velo_libpq_kegs}
          PATH_SUFFIXES include postgresql pgsql)
if(LIBPQ_LIBRARY AND LIBPQ_INCLUDE_DIR)
    set(VELO_HAVE_LIBPQ 1 CACHE INTERNAL "the pq module's cases can run")
    message(STATUS "velo: libpq found (${LIBPQ_LIBRARY}) — the `pq` module's "
                   "tests will run")
else()
    set(VELO_HAVE_LIBPQ 0 CACHE INTERNAL "the pq module's cases can run")
    message(STATUS "velo: libpq not found — the `pq` standard module's tests "
                   "will skip (the module itself still builds)")
endif()

# --- Layer 4: shell apps (builtin commands) ---------------------------------
# The shell (modules/shell/vsh.velo) and the C half of its commands; reads the
# core scheduler registry for ps/proc.
# Depends on velo_lib for the `eval` command's Lisp evaluator — the intended
# home of the "meta/lisp layer"; the dependency stays downward (lib -> core).
#
# …and on velo_lang for module_command.c (EMB4): the bridge installs the print
# stream a velo-written command's output must reach (velo/lang/print_stream.h),
# and that seam is COMPILED into velo_lang_rt, not a header-only one,
# precisely so the installer and the generated module read the same object. The
# edge points downward like the lisp one (apps is layer 4, lang is 2b) and adds
# no cycle: velo_lang links velo_lib links velo_core and knows nothing of apps.
# …and it carries the COMMANDS WRITTEN IN VELO and the shell itself: the
# modules VELO_APPS_VELO_MODULES lists below. builtins.c holds a stage
# command's table row and runs it through velo_apps_module_command_run; the
# behaviour is the module's .velo.
#
# THE BUILD IS TWO-STAGE (docs/two-stage-build.md). `velo` links these modules,
# so the binary that emits their C cannot be `velo` itself. `velo_stage1` is
# the whole compiler, passes included, with the hand-written apps code and NO
# velo-written module (linked_modules_stage1.c answers every lookup with NULL);
# `velo` is the same objects plus the modules and the generated lookup table.
# The hand-written apps sources are therefore an OBJECT library both share.
add_library(velo_apps_c OBJECT
            velo/apps/builtins.c
            velo/apps/daemon_client.c
            velo/apps/daemon.c
            velo/apps/daemon_cage.c
            velo/apps/daemon_program.c
            velo/apps/daemon_wire.c
            velo/apps/debug_dap.c
            velo/apps/debug_repl.c
            velo/apps/debug_shell.c
            velo/apps/linked_modules.c
            velo/apps/live_view.c
            velo/apps/module_command.c
            velo/apps/module_stage.c
            velo/apps/nursery_job.c
            velo/apps/shell_host.c
            velo/apps/scaffold.c
            velo/apps/shell_history.c
            velo/apps/shell_scope.c)
target_link_libraries(velo_apps_c PUBLIC velo_lang velo_lib velo_core)
# scaffold.c #includes the generated file table; the .inc's own changes ride
# the compiler's depfile.
add_dependencies(velo_apps_c velo_scaffold_embed)
target_include_directories(velo_apps_c PRIVATE ${CMAKE_CURRENT_BINARY_DIR})

# THE VELO-WRITTEN MODULES `velo` LINKS, one row each: a path under modules/,
# whose stem is the module's name (`velo_apps_linked_module("<stem>")`).
# Adding one is this row; a shell command also needs its `_commands` row in
# modules/shell/vsh.velo and, for a stage command, its name in builtins.c's
# k_stage_modules. The loader merges a whole imported module's declarations,
# so two modules importing the same stdlib module need distinct
# `@abi[prefix=...]`s (head/tail/wc carry their own beside cat's default).
set(VELO_APPS_VELO_MODULES
    echo/echo.velo
    version/version.velo
    ps/ps.velo
    dbg/dbg.velo
    date/date.velo
    uptime/uptime.velo
    ping/ping.velo
    ls/ls.velo
    cd/cd.velo
    pwd/pwd.velo
    cat/cat.velo
    dap/dap.velo
    head/head.velo
    tail/tail.velo
    wc/wc.velo
    grep/grep.velo
    sed/sed.velo
    shell/vsh.velo)

# WHERE THE MODULES' C COMES FROM: the stage-1 compiler emits each one into
# this build directory (docs/two-stage-build.md), never into the source tree.
# Natively that is `velo_stage1`, built here. A cross build cannot run its own
# binaries, so it emits with a HOST compiler: -DVELO_EXECUTABLE=<a native
# velo> when given (cmake/VeloModule.cmake's option), else a host stage 1
# this build configures and builds itself under stage1-host/.
if(_VELO_STAGE1_HOST AND CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR
            "the host stage 1 was configured as a cross build: check "
            "CMAKE_TOOLCHAIN_FILE and CC in the environment")
endif()
if(NOT CMAKE_CROSSCOMPILING)
    set(_velo_stage1_cmd "$<TARGET_FILE:velo_stage1>")
    # The TARGET NAME: a target-level ordering edge and a file-level one.
    set(_velo_stage1_dep velo_stage1)
elseif(VELO_EXECUTABLE)
    get_filename_component(_velo_stage1_cmd "${VELO_EXECUTABLE}" ABSOLUTE)
    if(NOT EXISTS "${_velo_stage1_cmd}")
        message(FATAL_ERROR
                "VELO_EXECUTABLE names no such file: '${_velo_stage1_cmd}'")
    endif()
    set(_velo_stage1_dep "${_velo_stage1_cmd}")
else()
    get_property(_velo_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
    if(_velo_multi_config)
        # The host build would put its binary in a per-config directory no
        # path here can name ahead of the build.
        message(FATAL_ERROR
                "a cross build with a multi-config generator "
                "(${CMAKE_GENERATOR}) needs -DVELO_EXECUTABLE=<a native velo> "
                "to emit the shell modules (docs/two-stage-build.md)")
    endif()
    include(ExternalProject)
    set(_velo_stage1_host "${CMAKE_BINARY_DIR}/stage1-host")
    set(_velo_stage1_cmd
        "${_velo_stage1_host}/src/velo_stage1${CMAKE_HOST_EXECUTABLE_SUFFIX}")
    if(CMAKE_GENERATOR MATCHES "Makefiles")
        # $(MAKE) joins the outer make's jobserver: the host build shares
        # the -j the caller gave instead of adding its own.
        set(_velo_stage1_build "$(MAKE)" velo_stage1)
    else()
        # No jobserver to join: a fixed, modest width (CLAUDE.md's -j cap).
        set(_velo_stage1_build ${CMAKE_COMMAND} --build . --target velo_stage1
                               --parallel 4)
    endif()
    # The HOST configure must not see the caller's cross setup: an empty
    # CMAKE_TOOLCHAIN_FILE defeats the environment variable of that name, and
    # the compiler and flag variables are unset around it. _VELO_STAGE1_HOST
    # marks the inner build, which refuses to be a cross build itself.
    ExternalProject_Add(velo_stage1_host
        SOURCE_DIR "${CMAKE_SOURCE_DIR}"
        BINARY_DIR "${_velo_stage1_host}"
        CONFIGURE_COMMAND
            ${CMAKE_COMMAND} -E env --unset=CC --unset=CFLAGS --unset=CPPFLAGS
            --unset=LDFLAGS --unset=CMAKE_TOOLCHAIN_FILE
            ${CMAKE_COMMAND} -S <SOURCE_DIR> -B <BINARY_DIR>
            -G ${CMAKE_GENERATOR} -DCMAKE_TOOLCHAIN_FILE=
            -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE} -D_VELO_STAGE1_HOST=ON
        BUILD_COMMAND ${_velo_stage1_build}
        # Always asked, so a compiler edit reaches the host stage 1; its own
        # build is incremental, and the emits below rerun only when its
        # binary changed.
        BUILD_ALWAYS TRUE
        BUILD_BYPRODUCTS "${_velo_stage1_cmd}"
        INSTALL_COMMAND "")
    set(_velo_stage1_dep velo_stage1_host "${_velo_stage1_cmd}")
endif()

# One emit per module, each into a directory named for the module (unique:
# its manifest symbol is), because VeloEmitModule.cmake stages through a
# per-directory temporary. Besides the compiler, an emit
# depends on its source's directory: a module imports its siblings
# (vsh.velo's vsh_*.velo); the stdlib is embedded in the compiler.
# The emit's OUTPUT is a stamp and the .gen.c a BYPRODUCT it rewrites only when
# its bytes changed, so a compiler edit that leaves a module's C alone re-runs
# the emit but not that module's compile, under Make and Ninja alike (the
# stamps are velo_apps sources so Make runs them; check_two_stage_build.sh).
set(_velo_apps_gen_units "")
set(_velo_apps_gen_stamps "")
set(_velo_apps_externs "")
set(_velo_apps_rows "")
foreach(_rel IN LISTS VELO_APPS_VELO_MODULES)
    get_filename_component(_name "${_rel}" NAME_WE)
    get_filename_component(_dir "${_rel}" DIRECTORY)
    set(_src "${CMAKE_CURRENT_SOURCE_DIR}/../modules/${_rel}")
    set(_out "${CMAKE_CURRENT_BINARY_DIR}/modules/${_name}/${_name}.gen.c")
    set(_stamp "${CMAKE_CURRENT_BINARY_DIR}/modules/${_name}/${_name}.stamp")
    file(GLOB _siblings CONFIGURE_DEPENDS
         "${CMAKE_CURRENT_SOURCE_DIR}/../modules/${_dir}/*.velo")
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/modules/${_name}")
    add_custom_command(
        OUTPUT "${_stamp}"
        BYPRODUCTS "${_out}"
        COMMAND ${CMAKE_COMMAND}
                -DVELO_EXE=${_velo_stage1_cmd}
                -DVELO_SRC=${_src}
                -DVELO_OUT_C=${_out}
                -DVELO_STAMP=${_stamp}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/VeloEmitModule.cmake"
        DEPENDS ${_velo_stage1_dep} ${_siblings}
        VERBATIM
        COMMENT "velo stage 1: --emit-module ${_name}.velo")
    list(APPEND _velo_apps_gen_units "${_out}")
    list(APPEND _velo_apps_gen_stamps "${_stamp}")
    string(APPEND _velo_apps_externs
           "extern const velo_module_manifest_t velo_module_${_name};\n")
    string(APPEND _velo_apps_rows
           "    {\"${_name}\", &velo_module_${_name}},\n")
endforeach()

set(VELO_APPS_LINKED_MODULES_C
    "${CMAKE_CURRENT_BINARY_DIR}/velo_apps_linked_modules.c")
file(GENERATE OUTPUT "${VELO_APPS_LINKED_MODULES_C}" CONTENT
"/* Generated from VELO_APPS_VELO_MODULES (src/CMakeLists.txt). Do not edit. */
#include \"velo/apps/linked_modules.h\"

#include <stddef.h>
#include <string.h>

#include \"velo/module.h\"

${_velo_apps_externs}
static const struct {
    const char *name;
    const velo_module_manifest_t *manifest;
} k_linked[] = {
${_velo_apps_rows}};

const velo_module_manifest_t *
velo_apps_linked_module(const char *name)
{
    for (size_t i = 0; i < sizeof(k_linked) / sizeof(k_linked[0]); i++) {
        if (strcmp(name, k_linked[i].name) == 0) {
            return k_linked[i].manifest;
        }
    }
    return NULL;
}
")

# Make has no rule for a byproduct: a .gen.c deleted on its own beside a
# current stamp would fail every build. So, under Make only, a guard that runs
# before velo_apps drops the stamp of any missing .gen.c and the emit re-runs.
# Ninja knows the byproduct as an edge output and re-emits by itself.
if(CMAKE_GENERATOR MATCHES "Makefiles")
    set(_velo_apps_guard_body "")
    foreach(_unit IN LISTS _velo_apps_gen_units)
        string(REGEX REPLACE "\\.gen\\.c$" ".stamp" _stamp "${_unit}")
        string(APPEND _velo_apps_guard_body
               "if(NOT EXISTS \"${_unit}\")\n"
               "    file(REMOVE \"${_stamp}\")\n"
               "endif()\n")
    endforeach()
    set(_velo_apps_guard
        "${CMAKE_CURRENT_BINARY_DIR}/velo_apps_emit_guard.cmake")
    file(GENERATE OUTPUT "${_velo_apps_guard}"
         CONTENT "${_velo_apps_guard_body}")
    add_custom_target(velo_apps_emit_guard
                      COMMAND ${CMAKE_COMMAND} -P "${_velo_apps_guard}"
                      VERBATIM)
endif()

add_library(velo_apps STATIC
            $<TARGET_OBJECTS:velo_apps_c>
            "${VELO_APPS_LINKED_MODULES_C}"
            ${_velo_apps_gen_units}
            ${_velo_apps_gen_stamps})
target_link_libraries(velo_apps PUBLIC velo_lang velo_lib velo_core)
if(TARGET velo_apps_emit_guard)
    add_dependencies(velo_apps velo_apps_emit_guard)
endif()
if(NOT MSVC)
    # -fwrapv is a BELT since gitea #789, not load-bearing: a domain `int` is
    # 64-bit WRAPPING and the emitted C wraps through the int_ops.h helpers
    # (tools/codegen_parity.cflags no longer carries the flag). Same flag as
    # cmake/VeloModule.cmake. MSVC has no equivalent and wraps in practice on
    # the targets velo supports.
    set_source_files_properties(${_velo_apps_gen_units}
                                PROPERTIES COMPILE_OPTIONS -fwrapv)
endif()

# --- Layer 4b: statically-linked modules ------------------------------------
# Modules are reusable namespaces of task factories (see include/velo/module.h),
# compiled into the binary and registered at startup. VELO_MODULES is a
# semicolon-separated list of module names; each <name> is built from
# modules/<name>/<name>.c (which declares VELO_MODULE(<name>, ...)). A generated
# registration unit lists the selected manifests and registers them. The list is
# empty by default, so a stock build links no modules; the generated
# velo_modules_register_static() then has an empty body.
set(VELO_MODULES "" CACHE STRING
    "Semicolon-separated list of modules to statically link (modules/<name>/<name>.c or <name>.velo)")

# A MODULE SOURCE MAY BE WRITTEN IN VELO (EMB3). modules/<name>/<name>.velo is a
# drop-in for modules/<name>/<name>.c: `velo --emit-module` packages it as the
# very same `VELO_MODULE(<name>, ...)` manifest a hand-written module declares,
# so the generated registration unit below — which knows only the symbol
# `velo_module_<name>` — needs no arm for it and gets none. That is the whole
# integration: the loader, the registry, the ABI gates and the plugin path are
# all unchanged, and the only thing that moved is where the .c comes from.
#
# THE STATIC ARM IS A BOOTSTRAP CYCLE, AND IT IS REAL. A `.velo` module has to
# be emitted BY the `velo` binary, and `VELO_MODULES` links the result INTO
# that same binary — so `velo_modules` depends on `velo` which depends on
# `velo_modules`. CMake detects it and refuses to generate ("the inter-target
# dependency graph contains the following strongly connected component"),
# which is the honest answer: velo cannot statically carry a module written in
# the language velo compiles, using itself to compile it.
#
# It is a property of THIS tree only. A downstream host has no cycle — its
# executable links velo_add_module()'s target and the compiler is a different
# binary — and neither does the PLUGIN arm here, because nothing links a
# plugin. So the two working paths are named in the refusal, and the third,
# `-DVELO_EXECUTABLE=<a velo built earlier>`, is allowed: pointing the emit at
# a binary OUTSIDE this build cuts the edge that closes the loop.
#
# _velo_intree_module_source() resolves <out_src> in the CALLER: the
# hand-written .c, or the path the emit command will write. Exactly one of the
# two must exist — a directory holding both would leave "which one is the
# module?" to file order. <into_velo> says whether the consumer is linked INTO
# the velo executable, which is the whole difference between the two loops
# below. It is `_`-prefixed and named for this tree because it hardcodes
# modules/<name>/<name>.*; the reusable half lives in cmake/VeloModule.cmake.
include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/VeloModule.cmake")
function(_velo_intree_module_source _label _name _into_velo _out_src)
    set(_c "${CMAKE_CURRENT_SOURCE_DIR}/../modules/${_name}/${_name}.c")
    set(_velo "${CMAKE_CURRENT_SOURCE_DIR}/../modules/${_name}/${_name}.velo")
    if(EXISTS "${_c}" AND EXISTS "${_velo}")
        message(FATAL_ERROR
                "${_label}: module '${_name}' has BOTH ${_name}.c and "
                "${_name}.velo — one module, one source; delete one")
    elseif(EXISTS "${_c}")
        set(${_out_src} "${_c}" PARENT_SCOPE)
    elseif(EXISTS "${_velo}")
        if(_into_velo)
            if(NOT VELO_EXECUTABLE)
                message(FATAL_ERROR
                        "${_label}: module '${_name}' is written in velo, and "
                        "VELO_MODULES links it INTO the velo binary that would "
                        "have to compile it — a build cycle. Either build it "
                        "as a plugin (-DVELO_PLUGINS=${_name}, no link edge), "
                        "or emit it with a velo built earlier "
                        "(-DVELO_EXECUTABLE=<path to a velo>). Out of tree "
                        "neither applies: use velo_add_module().")
            endif()
        endif()
        # Per-consumer output directory: the static library and the plugin
        # compile the same source with DIFFERENT definitions
        # (VELO_MODULE_SHARED), so they must not share a generated file — and
        # add_custom_command's OUTPUT must be unique per consumer anyway.
        set(_gen "${CMAKE_CURRENT_BINARY_DIR}/${_label}.velo.dir/${_name}.c")
        if(_into_velo)
            # NO COMPILER_TARGET: naming the in-tree `velo` here is precisely
            # the edge that closes the loop. Omitting it makes
            # velo_module_compiler() fall through to VELO_EXECUTABLE — a binary
            # outside this build — which the refusal above has already
            # guaranteed is set.
            velo_module_emit_command("${_label}: ${_name}.velo" "${_velo}"
                                     "${_gen}")
        else()
            # `add_executable(velo ...)` is ~120 lines BELOW this block, so
            # `if(TARGET velo)` is false here; both edges the command needs
            # resolve at GENERATE time, so naming the later target is correct.
            velo_module_emit_command("${_label}: ${_name}.velo" "${_velo}"
                                     "${_gen}" COMPILER_TARGET velo)
        endif()
        set(${_out_src} "${_gen}" PARENT_SCOPE)
    else()
        message(FATAL_ERROR
                "${_label}: module '${_name}' has no source at ${_c} "
                "or ${_velo}")
    endif()
endfunction()

set(VELO_MODULE_EXTERNS "")
set(VELO_MODULE_CALLS "")
set(VELO_MODULE_SOURCES "")
foreach(_mod IN LISTS VELO_MODULES)
    _velo_intree_module_source(velo_modules "${_mod}" TRUE _mod_src)
    list(APPEND VELO_MODULE_SOURCES "${_mod_src}")
    string(APPEND VELO_MODULE_EXTERNS
           "extern const velo_module_manifest_t velo_module_${_mod};\n")
    string(APPEND VELO_MODULE_CALLS
           "    velo_module_register(&velo_module_${_mod});\n")
endforeach()

set(VELO_MODULE_REGISTRY_C "${CMAKE_CURRENT_BINARY_DIR}/module_registry_generated.c")
file(GENERATE OUTPUT "${VELO_MODULE_REGISTRY_C}" CONTENT
"/* Generated from the VELO_MODULES CMake option. Do not edit. */
#include \"velo/module.h\"

${VELO_MODULE_EXTERNS}
void
velo_modules_register_static(void)
{
${VELO_MODULE_CALLS}}
")

add_library(velo_modules STATIC ${VELO_MODULE_REGISTRY_C} ${VELO_MODULE_SOURCES})
# velo_lang_rt, not velo_core: a module GENERATED from a .velo (EMB3) is emitted
# native C over the whole runtime — the arena, the pools, the string helpers —
# and velo_lang_rt PUBLIC-links velo_lib which PUBLIC-links velo_core, so naming
# the top of the stack names all three. A hand-written C module that touches
# only core is unaffected: an unused archive contributes nothing.
target_link_libraries(velo_modules PUBLIC velo_lang_rt)
if(VELO_MODULE_SOURCES AND NOT MSVC)
    # A domain `int` is 64-bit WRAPPING; -fwrapv is a belt since gitea #789.
    # Applied to the whole target rather than per-source: a hand-written C
    # module is not harmed by defined signed overflow, and a per-file property
    # would be a second place to remember.
    target_compile_options(velo_modules PRIVATE -fwrapv)
endif()

# --- Layer 4c: loadable plugin modules (dlopen) -----------------------------
# POSIX only: a MODULE library is dlopen'd at runtime, so its velo_* references
# resolve against the host executable (which exports them via ENABLE_EXPORTS) —
# we deliberately do NOT link velo_core into the plugin and do NOT pass
# -Wl,--no-undefined (ELF resolves the undefined velo_* at load). On Windows the
# dynlib shim + scanner still compile into velo_core, but PE/COFF cannot leave
# imports undefined, so the loadable plugins themselves are skipped here.
# VELO_PLUGINS is distinct from VELO_MODULES: the same modules/<name>/<name>.c
# may appear in both (built once statically, once as a .so with VELO_MODULE_SHARED).
set(VELO_PLUGINS "" CACHE STRING
    "Semicolon-separated list of modules to build as loadable plugins (.so)")

# A plugin leaves its velo_* undefined for the host to supply at load. ELF
# allows that by default; Mach-O's ld64 refuses an undefined symbol in a
# bundle unless told to look it up at load time.
function(velo_plugin_link_options _target)
    if(APPLE)
        target_link_options(${_target} PRIVATE -undefined dynamic_lookup)
    endif()
endfunction()

function(velo_add_plugin _name)
    # A .velo module (EMB3) reaches the plugin arm with NOTHING added: the
    # generated unit's VELO_MODULE emits the fixed `velo_module_entry` export
    # under VELO_MODULE_SHARED exactly as a hand-written one does, and the
    # emitted C's velo_* references resolve from the host like every other
    # symbol here. The emit command is per-consumer (see the resolver above),
    # so this target's generated .c is its own file and can carry the
    # definition without disturbing the static build's.
    _velo_intree_module_source(velo_plugin_${_name} "${_name}" FALSE _src)
    add_library(velo_plugin_${_name} MODULE "${_src}")
    target_include_directories(velo_plugin_${_name} PRIVATE ${VELO_INCLUDE_DIRS})
    target_compile_definitions(velo_plugin_${_name} PRIVATE VELO_MODULE_SHARED)
    set_target_properties(velo_plugin_${_name} PROPERTIES PREFIX "lib")
    velo_plugin_link_options(velo_plugin_${_name})
    if(NOT MSVC)
        target_compile_options(velo_plugin_${_name} PRIVATE -fwrapv)
    endif()
    # NOTE: no target_link_libraries(velo_core) — velo_* resolve from the host.
endfunction()

if(NOT WIN32)
    foreach(_plugin IN LISTS VELO_PLUGINS)
        velo_add_plugin(${_plugin})
    endforeach()
endif()

# `velo --emit-exe` compiles a program's emitted C together with the ONE
# program entry every parity harness also links (tests/system/codegen_driver.c,
# 0BSD), so its text rides inside the binary: an exe needs no source tree to
# find its `main`. A target of its own, so velo and velo_stage1 (both built
# from velo_main's objects) never run the generator twice at once.
set(VELO_PROGRAM_MAIN_INC "${CMAKE_CURRENT_BINARY_DIR}/velo_program_main.inc")
add_custom_command(
    OUTPUT ${VELO_PROGRAM_MAIN_INC}
    COMMAND ${CMAKE_COMMAND}
            -DEMBED_IN=${CMAKE_SOURCE_DIR}/tests/system/codegen_driver.c
            -DEMBED_OUT=${VELO_PROGRAM_MAIN_INC}
            -DEMBED_NAME=velo_program_main_src
            -P ${CMAKE_SOURCE_DIR}/cmake/embed_file.cmake
    DEPENDS ${CMAKE_SOURCE_DIR}/tests/system/codegen_driver.c
            ${CMAKE_SOURCE_DIR}/cmake/embed_file.cmake
    COMMENT "Embedding the program entry for --emit-exe"
    VERBATIM)
add_custom_target(velo_program_main_embed DEPENDS ${VELO_PROGRAM_MAIN_INC})

# Create the main executable. The CLI parser is part of the executable, not the
# library layers (nothing else needs it). Its sources are an OBJECT library
# because the stage-1 compiler below is the same program linked without the
# velo-written modules, and the two must not drift apart in how it compiles.
add_library(velo_main OBJECT velo/main.c velo/main_emit.c
                             velo/main_emit_exe.c velo/main_lang.c velo/main_test.c
                             velo/cli.c)
add_dependencies(velo_main velo_program_main_embed)
target_include_directories(velo_main PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(velo_main PRIVATE velo_lang velo_lib velo_core)
add_executable(velo $<TARGET_OBJECTS:velo_main>)

# `veloattach`, the daemon's small client (docs/daemon-design.md, "The small
# client"): the client and wire code alone, no velo library, so it starts
# without the compiler, OpenBLAS or the runtime. It sits beside `velo`, whose
# build its HELLO names. Linux and macOS only: it finds its own executable
# through /proc/self/exe or _NSGetExecutablePath.
if(CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin)$")
    add_executable(veloattach velo/attach_main.c velo/apps/daemon_client.c
                               velo/apps/daemon_wire.c)
    target_include_directories(veloattach PRIVATE ${VELO_INCLUDE_DIRS})
endif()

# THE STAGE-1 COMPILER (docs/two-stage-build.md): `velo` minus the
# velo-written modules, which it emits for `velo`. It is a build tool, never
# installed and never run by a test: no export table, no retention flags (both
# serve the VM's host @externs at run time). Its `--shell`, `-c` and stage
# commands find no module and say so, as any unregistered module does.
# A cross build has none: it cannot run it (see VELO_APPS_VELO_MODULES).
if(NOT CMAKE_CROSSCOMPILING)
    add_executable(velo_stage1 $<TARGET_OBJECTS:velo_main>
                               $<TARGET_OBJECTS:velo_apps_c>
                               velo/apps/linked_modules_stage1.c)
    target_link_libraries(velo_stage1 PRIVATE velo_modules velo_lang velo_lib
                                              velo_core)
endif()

# The generator of src/velo/lang/prelude_tokens.gen.c (the prelude lexed
# once), run only by tools/check_prelude_tokens_fresh.sh; a build tool, never
# installed. A cross build has none (the table is checked in), and neither has
# a non-UNIX one, which does not register the gate.
if(UNIX AND NOT CMAKE_CROSSCOMPILING)
    add_executable(velo_prelude_tokens_gen
                   ${CMAKE_SOURCE_DIR}/tools/prelude_tokens_gen.c)
    target_link_libraries(velo_prelude_tokens_gen PRIVATE velo_lang velo_lib
                                                          velo_core)
endif()

# --emit-c --check compiles the emitted C with the SAME flags file the parity
# suite uses (tools/codegen_parity.cflags, or its cl twin
# tools/codegen_parity_msvc.cflags on an MSVC build) against the SAME headers — but the
# binary cannot know the repo at runtime, so the DEV build carries the source
# paths as defaults. Both are probed with access() before use and overridable
# ($VELO_CHECK_CFLAGS_FILE / $VELO_CHECK_INCLUDE), so an installed binary
# whose build tree is gone degrades to a clear diagnostic, never a wrong
# check.
target_compile_definitions(velo_main PRIVATE
    VELO_CHECK_CFLAGS_FILE_DEFAULT="${CMAKE_SOURCE_DIR}/tools/$<IF:$<BOOL:${MSVC}>,codegen_parity_msvc.cflags,codegen_parity.cflags>"
    VELO_CHECK_INCLUDE_DEFAULT="${CMAKE_SOURCE_DIR}/include")

# --emit-exe links the runtime archives of THIS build (the include dir is
# --check's default above): build-tree paths, so an installed velo whose tree
# is gone says so rather than linking something else. An MSVC velo also names
# the CRT those archives were built with, as tests/system's --msvc-crt does.
target_compile_definitions(velo_main PRIVATE
    VELO_EMIT_EXE_ARCHIVE_LANG_RT="$<TARGET_FILE:velo_lang_rt>"
    VELO_EMIT_EXE_ARCHIVE_LIB="$<TARGET_FILE:velo_lib>"
    VELO_EMIT_EXE_ARCHIVE_CORE="$<TARGET_FILE:velo_core>")
if(MSVC)
    target_compile_definitions(velo_main PRIVATE
        VELO_EMIT_EXE_MSVC_CRT="$<IF:$<CONFIG:Debug>,/MDd,/MD>")
endif()
# The app's own TU maps __FILE__ as the runtime archives do (CMakeLists.txt),
# when this build's compiler takes the flag.
if(VELO_HAVE_MACRO_PREFIX_MAP)
    target_compile_definitions(velo_main PRIVATE
        VELO_EMIT_EXE_MACRO_PREFIX_MAP=1)
endif()

# --link-libs prints the runtime's OWN optional dependencies too (DEC-T6-5(a),
# run_link_libs in main_emit.c). velo_lang_rt already carries VELO_LANG_HAVE_CBLAS as
# a PUBLIC definition; what only CMake knows is which of find_library's NAMES
# matched, so the `-l` spelling is handed down rather than guessed.
if(VELO_HAVE_CBLAS)
    target_compile_definitions(velo_main PRIVATE
                               VELO_CBLAS_NAME="${VELO_CBLAS_NAME}")
endif()
if(VELO_TLS_LIB_DIR)
    target_compile_definitions(velo_main PRIVATE
                               VELO_TLS_LIB_DIR="${VELO_TLS_LIB_DIR}")
endif()

# Export the host's velo_* symbols into the dynamic symbol table so dlopen'd
# plugins resolve them (GNU/Clang: -rdynamic; MinGW: an import library). If a
# plugin ever fails to resolve a velo_* the executable itself never references,
# force-retain it with -Wl,--whole-archive around velo_core or -u <sym>.
set_target_properties(velo PROPERTIES ENABLE_EXPORTS ON)

# The VM resolves every host @extern by dlsym, which nothing here references
# statically, so the linker would drop the archive member defining each. The
# keep-alive is generated from the host @extern scan by
# velo_export_host_externs below (gate host_exports_complete): no hand list.

# …and on Windows, surviving the link is not enough: GetProcAddress finds only
# what the image EXPORTS, and a MinGW executable exports nothing by default. So
# velo.exe had no export table at all, and every host-symbol `@extern` — the
# stdlib's tls, say — failed there the moment libffi made
# them reachable. --export-all-symbols is the MinGW spelling.
#
# MSVC HAS NO EQUIVALENT, so it links an explicit EXPORTS .def GENERATED from
# the host @extern declarations of the stdlib and of every module under
# modules/ (cmake/host_exports.cmake; the .def
# entry also retains the archive member, the keep-alive role above).
# VELO_WIN_EXPORTS_DEF=ON makes MinGW link the same .def instead, which is how
# the list is proven under wine. Both arms live in cmake/VeloHostExports.cmake;
# the C backend emits direct calls and needs neither.
include(${CMAKE_SOURCE_DIR}/cmake/VeloHostExports.cmake)
velo_export_host_externs(velo MODULES)

# Link the executable to the apps, modules, and library layers (which
# transitively pull core). velo_lang is linked in so `velo prog.velo` can
# compile + run a source file directly (a plain static lib over
# velo_lib->velo_core; non-circular).
target_link_libraries(velo PRIVATE velo_apps velo_modules velo_lang velo_lib velo_core)

# WHAT THE EXECUTABLE'S DYNAMIC SYMBOL TABLE HOLDS. ENABLE_EXPORTS publishes every
# default-visibility global, and a dlopened library binds its own undefined and
# interposable names to the executable first. The compiler is not an ABI, so the
# TOOL targets build hidden: a library's `unify` stays its own. The RUNTIME
# targets (velo_core, velo_lib, velo_lang_rt) keep default visibility: their
# velo_ names are what a plugin's C and a host @extern resolve, and an emitted
# program or --emit-lib library links them unchanged. A tool name a plugin must
# reach is spelled VELO_HOST_EXPORT (velo/module.h). The Lisp objects are the
# runtime's exception: nothing loaded reaches them and `lisp_` is not a reserved
# prefix. A plugin keeps default visibility: it loads RTLD_LOCAL, so its names
# reach nothing, and the host dlsyms them. Gate `dynamic_exports`; the rule is
# docs/dev/architecture-layers.md#what-the-executable-exports.
#
# GNU/Clang on ELF only: PE exports nothing unasked and binds per import, so
# MSVC and MinGW keep their .def / --export-all-symbols (VeloHostExports.cmake).
if(NOT WIN32)
    set_target_properties(velo velo_main velo_lang velo_apps_c velo_apps
                          velo_modules PROPERTIES C_VISIBILITY_PRESET hidden)
    if(TARGET velo_stage1)
        set_target_properties(velo_stage1 PROPERTIES
                              C_VISIBILITY_PRESET hidden)
    endif()
    set_source_files_properties(velo/lib/lisp.c velo/lib/lisp_eval.c
                                velo/lib/lisp_repl.c velo/lib/lisp_session.c
                                PROPERTIES COMPILE_OPTIONS -fvisibility=hidden)
endif()

# Strict warnings applied to OUR code only — Unity test functions are
# deliberately prototype-less and the vendored framework is not ISO-clean, so
# the test targets are left out.
#
#   * Linkage: a non-static function or global with no prototype in a header
#     should almost always be static. Clang spells the variable-leak warning
#     -Wmissing-variable-declarations; GCC folds variables into
#     -Wmissing-declarations. Functions are -Wmissing-prototypes on both. These
#     are errors — an accidental upward dependency should fail the build.
#   * -Wpedantic (warn, NOT error): keep the library ISO C11, catching a GNU
#     extension AT THE SOURCE rather than three hops downstream when the codegen
#     backend emits it into a user's program (the two codegen-parity suites
#     already reject a non-ISO *emitted* program with -pedantic-errors). Left as
#     a warning, not -Werror, because -Wpedantic's exact diagnostics vary across
#     compiler versions and it should not break a contributor's build. Not set
#     for MSVC (this branch is GNU/Clang-only), which does not understand it.
#   * -Werror=unused-result: velo_ref_dec's must-check return is the
#     enforcement of its caller-frees contract — a dec site that drops the
#     result has silently decided nothing happens at zero, which is the #64
#     bare-free class. A warning that scrolls by does not bite; an error does.
#     SCOPE GAP, stated: these flags reach only the library targets, so a raw
#     velo_ref_dec in tests/ warns without failing. Test code should be using
#     velo_task_release/velo_future_release anyway; the library is where a
#     dropped result becomes a shipped leak.
#   * -Werror=switch: gitea #312's compile-time guard. A `switch` over an
#     enum with NO `default:` label already warns on an unhandled value on
#     both compilers once the check is enabled (-Wswitch needs -Wall/-Wextra
#     or an explicit -Wswitch/-Werror=switch — MEASURED on this box's GCC
#     15.2.0: a bare `gcc -c` with no flags stays silent on an unhandled
#     enum value, `-Wswitch` alone warns) — promoting it to an error is what
#     turns
#     classify_async_stmt's cg_stmt_shape_t (codegen_gate_domain.c /
#     codegen_gate_internal.h) into a real compile-time census: every
#     async/Domain statement-list walker that consults it switches with no
#     default, so adding a shape without teaching every walker about it
#     fails the BUILD instead of shipping a silent gate/emitter drift (the
#     #87/#249/#299 bug class). This was Clang-only before #312 — GCC (this
#     box's default compiler; `cc --version` here is GCC) had NO -Werror on
#     an unhandled switch case at all, so the exact guard the issue asks for
#     was silently absent on the compiler this repo actually builds with day
#     to day. Verified safe to add tree-wide: every existing `.c` under
#     src/velo (core/lib/lang/shell/apps) syntax-checks clean under
#     -Werror=switch before this change (no pre-existing switch-without-
#     default was relying on the warning staying non-fatal).
if(CMAKE_C_COMPILER_ID MATCHES "Clang")
    set(VELO_STRICT_WARNINGS
        -Werror=missing-prototypes
        -Werror=missing-variable-declarations
        -Werror=unused-result
        -Werror=switch
        -Wpedantic)
elseif(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    set(VELO_STRICT_WARNINGS
        -Werror=missing-prototypes
        -Werror=missing-declarations
        -Werror=unused-result
        -Werror=switch
        -Wpedantic)
endif()
if(VELO_STRICT_WARNINGS)
    target_compile_options(velo_core PRIVATE ${VELO_STRICT_WARNINGS})
    target_compile_options(velo_lib PRIVATE ${VELO_STRICT_WARNINGS})
    target_compile_options(velo_lang_rt PRIVATE ${VELO_STRICT_WARNINGS})
    target_compile_options(velo_lang PRIVATE ${VELO_STRICT_WARNINGS})
    target_compile_options(velo_apps_c PRIVATE ${VELO_STRICT_WARNINGS})
    target_compile_options(velo_apps PRIVATE ${VELO_STRICT_WARNINGS})
    target_compile_options(velo_modules PRIVATE ${VELO_STRICT_WARNINGS})
    target_compile_options(velo_main PRIVATE ${VELO_STRICT_WARNINGS})
    if(TARGET velo_stage1)
        target_compile_options(velo_stage1 PRIVATE ${VELO_STRICT_WARNINGS})
    endif()
endif()

# Every native program links the runtime archives, and the linker pulls an
# archive member whole for one reference to it. One section per function and
# per object lets the program's link (`--gc-sections`, Apple's `-dead_strip`,
# MSVC's /OPT:REF: velo --emit-exe and velo_add_executable) keep only what the
# program reaches. velo itself links with no gc: it exports the runtime to
# plugins (gate `dynamic_exports`). Measurements: docs/dev/build-options.md.
if(MSVC)
    set(VELO_RUNTIME_SECTION_FLAGS /Gy /Gw)
elseif(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    set(VELO_RUNTIME_SECTION_FLAGS -ffunction-sections -fdata-sections)
endif()
foreach(_rt velo_core velo_lib velo_lang_rt)
    target_compile_options(${_rt} PRIVATE ${VELO_RUNTIME_SECTION_FLAGS})
endforeach()
