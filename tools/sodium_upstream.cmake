# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
#
# Upstream's own tests against the vendored libsodium as velo builds it: the
# gate `sodium_upstream` (docs/sodium-design.md section 9). A wrong row of
# src/velo/lib/sodium/velo_sodium_config.h shows here (without HAVE_SYSCONF,
# sodium_malloc asserts), so the gate runs on every toolchain: gcc and clang
# (Linux, macOS), MinGW under wine, MSVC. Run as a script, so it needs no
# shell on Windows:
#
#   cmake -DVELO_ROOT=<repo> -DVELO_LIB=<libvelo_lib archive> -DWORK=<dir>
#         [-DFETCH_DIR=<dir>] [-DGENERATOR=<g>] [-DPLATFORM=<a>]
#         [-DC_COMPILER=<cc>]
#         [-DCONFIG=<cfg>] [-DTOOLCHAIN=<file>] [-DEMULATOR=<runner>]
#         -P sodium_upstream.cmake
#
# 1. Fetches the release at the SHA-256 src/velo/lib/sodium/VENDOR.txt pins
#    into FETCH_DIR (default WORK; kept and reused while it verifies; never in
#    the tree). WORK holds the unpacked release, the build and the run.
#    Offline: prints `sodium_upstream: SKIP` (the ctest case skips on it). A
#    download whose hash differs FAILS: the release is not what was vendored.
# 2. Holds every vendored file (all but velo's own three) to the release's
#    bytes: the code is never edited (docs/sodium-design.md section 2); with
#    Python, also tools/sodium_vendor.py check (the set is complete and has
#    nothing over). The release site first, upstream's GitHub release second.
# 3. Builds upstream's test programs (TESTS below, each linking only what the
#    subset holds) with the config and prefix headers force-included, against
#    VELO_LIB, the archive the build made, with the same compiler, generator
#    and configuration (TOOLCHAIN for a cross build); and runs each from a
#    directory holding the .exp files (through EMULATOR, wine for MinGW).
#    cmptest.h compares a test's output with its .exp: exit 0 is a pass.
# Exit 0 every test passed, 1 a failure (each named).

cmake_minimum_required(VERSION 3.21)

foreach(_v VELO_ROOT VELO_LIB WORK)
    if(NOT DEFINED ${_v} OR "${${_v}}" STREQUAL "")
        message(FATAL_ERROR "sodium_upstream: -D${_v}= is required")
    endif()
endforeach()

set(_url "https://download.libsodium.org/libsodium/releases/libsodium-1.0.22.tar.gz")
set(_mirror "https://github.com/jedisct1/libsodium/releases/download/1.0.22-RELEASE/libsodium-1.0.22.tar.gz")
set(_dir "${VELO_ROOT}/src/velo/lib/sodium")
file(STRINGS "${_dir}/VENDOR.txt" _sha_line REGEX "^SHA-256: ")
string(REGEX REPLACE "^SHA-256: +([0-9a-f]+).*" "\\1" _sha "${_sha_line}")
if(NOT _sha MATCHES "^[0-9a-f]+$")
    message(FATAL_ERROR "sodium_upstream: VENDOR.txt pins no SHA-256")
endif()

# Every upstream test that links against the subset alone (60 of the
# release's 81 in test/default): the v1 primitives and what they rest on.
set(TESTS
    aead_aegis128l aead_aegis256 aead_xchacha20poly1305 box box2 box7 box8
    box_easy box_easy2 box_seal box_seed chacha20 codecs codecs2 codecs3
    core2 core3 core4 core5 core6 core_keccak1600 ed25519_convert
    generichash generichash2 generichash3 hash hash3 hash_sha3256
    hash_sha3512 kdf kem kem_mlkem768 kem_xwing kx pwhash_argon2i
    pwhash_argon2id pwhash_argon2id2 randombytes scalarmult scalarmult2
    scalarmult5 scalarmult6 scalarmult7 scalarmult8 secretbox secretbox2
    secretbox7 secretbox8 secretbox_easy secretbox_easy2
    secretstream_xchacha20poly1305 sign sodium_core sodium_utils
    sodium_utils3 stream2 verify1 xchacha20 xof_shake128 xof_shake256)

# 1. The release.
if(NOT DEFINED FETCH_DIR OR FETCH_DIR STREQUAL "")
    set(FETCH_DIR "${WORK}")
endif()
file(MAKE_DIRECTORY "${WORK}" "${FETCH_DIR}")
set(_tar "${FETCH_DIR}/libsodium-${_sha}.tar.gz")
set(_have 0)
if(EXISTS "${_tar}")
    file(SHA256 "${_tar}" _got)
    if(_got STREQUAL _sha)
        set(_have 1)
    endif()
endif()
if(NOT _have)
    # The release site first, then upstream's GitHub release. A transport
    # error everywhere is offline (SKIP); an HTTP error status (curl 22) from
    # every URL means the release moved (FAIL), never a silent skip.
    set(_fetched "")
    set(_http_error 0)
    set(_errors "")
    foreach(_u "${_url}" "${_mirror}")
        file(DOWNLOAD "${_u}" "${_tar}.part" TIMEOUT 120 STATUS _st)
        list(GET _st 0 _code)
        if(_code EQUAL 0)
            set(_fetched "${_u}")
            break()
        endif()
        file(REMOVE "${_tar}.part")
        list(APPEND _errors "${_u}: ${_st}")
        if(_code EQUAL 22)
            set(_http_error 1)
        endif()
    endforeach()
    if(_fetched STREQUAL "")
        if(_http_error)
            message(FATAL_ERROR "sodium_upstream: FAIL: the release answered "
                                "an HTTP error: ${_errors}")
        endif()
        message("sodium_upstream: SKIP: could not fetch the release (${_errors}): offline?")
        return()
    endif()
    file(SHA256 "${_tar}.part" _got)
    if(NOT _got STREQUAL _sha)
        file(REMOVE "${_tar}.part")
        message(FATAL_ERROR "sodium_upstream: FAIL: ${_fetched} has SHA-256 "
                            "${_got}, VENDOR.txt pins ${_sha}")
    endif()
    file(RENAME "${_tar}.part" "${_tar}")
endif()
set(_unpack "${WORK}/release")
file(REMOVE_RECURSE "${_unpack}")
file(ARCHIVE_EXTRACT INPUT "${_tar}" DESTINATION "${_unpack}")
set(_rel "${_unpack}/libsodium-1.0.22")
if(NOT EXISTS "${_rel}/src/libsodium")
    message(FATAL_ERROR "sodium_upstream: FAIL: ${_tar} holds no libsodium-1.0.22/src/libsodium")
endif()

# 2. The vendored bytes are upstream's.
file(GLOB_RECURSE _vendored RELATIVE "${_dir}" "${_dir}/*")
set(_bad 0)
set(_n 0)
foreach(_f IN LISTS _vendored)
    if(_f MATCHES "^(VENDOR\\.txt|velo_sodium_config\\.h|velo_sodium_prefix\\.h)$")
        continue()
    endif()
    if(_f STREQUAL "LICENSE")
        set(_up "${_rel}/LICENSE")
    else()
        set(_up "${_rel}/src/libsodium/${_f}")
    endif()
    math(EXPR _n "${_n} + 1")
    if(NOT EXISTS "${_up}")
        message("sodium_upstream: src/velo/lib/sodium/${_f} is not in the release")
        set(_bad 1)
        continue()
    endif()
    file(SHA256 "${_dir}/${_f}" _a)
    file(SHA256 "${_up}" _b)
    if(NOT _a STREQUAL _b)
        message("sodium_upstream: src/velo/lib/sodium/${_f} differs from the release")
        set(_bad 1)
    endif()
endforeach()
if(_bad)
    message(FATAL_ERROR "sodium_upstream: FAIL: the vendored files are not the release's")
endif()
message("sodium_upstream: ${_n} vendored files equal to the release's")
# Completeness, where Python is at hand: every header the sources reach is
# present and nothing is left that the release's closure no longer names.
find_program(_py NAMES python3 python)
if(_py)
    execute_process(COMMAND "${_py}" -I "${VELO_ROOT}/tools/sodium_vendor.py"
                            check "${_rel}" "${_dir}"
                    RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
    if(NOT _rc EQUAL 0)
        message("${_out}")
        message(FATAL_ERROR "sodium_upstream: FAIL: tools/sodium_vendor.py check")
    endif()
    message("sodium_upstream: tools/sodium_vendor.py check: the set is the release's closure")
else()
    message("sodium_upstream: no Python: the closure check (sodium_vendor.py) skipped")
endif()

# 3. The tests, as their own project.
set(_proj "${WORK}/proj")
set(_bin "${WORK}/bin")
set(_run "${WORK}/run")
file(REMOVE_RECURSE "${_proj}" "${_bin}" "${_run}")
file(MAKE_DIRECTORY "${_proj}" "${_run}" "${_proj}/inc/sodium")
# sodium.h includes sodium/version.h, which configure writes; upstream ships
# the 1.0.22 one for its MSVC projects.
file(COPY "${_rel}/builds/msvc/version.h" DESTINATION "${_proj}/inc/sodium")
file(GLOB _exp "${_rel}/test/default/*.exp")
file(COPY ${_exp} DESTINATION "${_run}")
file(WRITE "${_proj}/CMakeLists.txt" "
cmake_minimum_required(VERSION 3.21)
project(sodium_upstream C)
find_package(Threads)
set(rel \"${_rel}\")
set(dir \"${_dir}\")
foreach(t ${TESTS})
    add_executable(\${t} \${rel}/test/default/\${t}.c)
    target_include_directories(\${t} PRIVATE \${CMAKE_SOURCE_DIR}/inc
        \${rel}/src/libsodium/include \${rel}/src/libsodium/include/sodium
        \${rel}/test/quirks)
    target_compile_definitions(\${t} PRIVATE TEST_NAME=\"\${t}\")
    if(MSVC)
        target_compile_options(\${t} PRIVATE /FI\${dir}/velo_sodium_config.h
            /FI\${dir}/velo_sodium_prefix.h /W0)
    else()
        target_compile_options(\${t} PRIVATE
            \"SHELL:-include \${dir}/velo_sodium_config.h\"
            \"SHELL:-include \${dir}/velo_sodium_prefix.h\" -w)
    endif()
    target_link_libraries(\${t} PRIVATE \"${VELO_LIB}\")
    if(TARGET Threads::Threads)
        target_link_libraries(\${t} PRIVATE Threads::Threads)
    endif()
    set_target_properties(\${t} PROPERTIES RUNTIME_OUTPUT_DIRECTORY \"${_run}\")
    foreach(c DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
        set_target_properties(\${t} PROPERTIES RUNTIME_OUTPUT_DIRECTORY_\${c} \"${_run}\")
    endforeach()
endforeach()
")

set(_cfg_args -S "${_proj}" -B "${_bin}")
if(DEFINED GENERATOR AND NOT GENERATOR STREQUAL "")
    list(APPEND _cfg_args -G "${GENERATOR}")
endif()
if(DEFINED PLATFORM AND NOT PLATFORM STREQUAL "")
    list(APPEND _cfg_args -A "${PLATFORM}")
endif()
if(DEFINED C_COMPILER AND NOT C_COMPILER STREQUAL "")
    list(APPEND _cfg_args "-DCMAKE_C_COMPILER=${C_COMPILER}")
endif()
if(DEFINED TOOLCHAIN AND NOT TOOLCHAIN STREQUAL "")
    list(APPEND _cfg_args "-DCMAKE_TOOLCHAIN_FILE=${TOOLCHAIN}")
endif()
if(NOT DEFINED CONFIG OR CONFIG STREQUAL "")
    set(CONFIG Debug)
endif()
list(APPEND _cfg_args "-DCMAKE_BUILD_TYPE=${CONFIG}")
execute_process(COMMAND "${CMAKE_COMMAND}" ${_cfg_args}
                RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
if(NOT _rc EQUAL 0)
    message("${_out}")
    message(FATAL_ERROR "sodium_upstream: FAIL: configuring the tests")
endif()
set(_jobs 4)
if(DEFINED ENV{VELO_SODIUM_UPSTREAM_JOBS})
    set(_jobs "$ENV{VELO_SODIUM_UPSTREAM_JOBS}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${_bin}" --config "${CONFIG}"
                        --parallel ${_jobs}
                RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
if(NOT _rc EQUAL 0)
    message("${_out}")
    message(FATAL_ERROR "sodium_upstream: FAIL: building the tests")
endif()

set(_failed "")
foreach(t IN LISTS TESTS)
    set(_exe "${_run}/${t}${CMAKE_EXECUTABLE_SUFFIX}")
    if(NOT EXISTS "${_exe}" AND EXISTS "${_run}/${t}.exe")
        set(_exe "${_run}/${t}.exe")
    endif()
    if(DEFINED EMULATOR AND NOT EMULATOR STREQUAL "")
        set(_cmd ${EMULATOR} "${_exe}")
    else()
        set(_cmd "${_exe}")
    endif()
    execute_process(COMMAND ${_cmd} WORKING_DIRECTORY "${_run}" TIMEOUT 600
                    RESULT_VARIABLE _rc OUTPUT_QUIET ERROR_QUIET)
    if(NOT _rc STREQUAL "0")
        message("sodium_upstream: ${t}: FAIL (${_rc})")
        list(APPEND _failed ${t})
    endif()
endforeach()
list(LENGTH TESTS _total)
if(_failed)
    list(LENGTH _failed _nf)
    message(FATAL_ERROR "sodium_upstream: FAIL: ${_nf} of ${_total} upstream tests failed: ${_failed}")
endif()
message("sodium_upstream: OK (${_total} upstream tests pass)")
