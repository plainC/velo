# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# System tests: black-box runs of the built `velo` binary driven by the Python
# runner (CLI/log fixtures + heuristic shell-command checks). Registered as a
# single ctest case that shells out to run_tests.py with the binary path.
find_package(Python3 COMPONENTS Interpreter)

if(Python3_Interpreter_FOUND)
    # ONE CTEST CASE PER run_tests.py GROUP, `system_<group>` (`--groups=`, the
    # shard unit tools/win_system_tests.sh already uses). The group names are
    # read from the table in run_tests.py at configure time, so a new group is
    # registered by existing; tools/check_system_groups.sh (ctest case
    # `system_groups_registered`) compares what was registered, written to
    # system_groups_registered.txt, with `run_tests.py --list-groups`.
    # MEASURED (this box, load ~25, 2026-11-05): the whole suite as one case
    # ran 412 s, of which shell_pipes 115 s, cores 111 s and nesting_limit
    # 124 s, codegen_parity 29 s, connect_park 9 s, diag 7 s, classifier_serve
    # 5 s, lang 5 s and every other group under 2 s. So the three long groups
    # get TIMEOUT 1200 (their 115-124 s at load 3x, plus the loaded-host
    # rerun of systest/retry.py), the rest 600; cores and codegen_parity
    # (compiles generated C) hold 2 PROCESSORS, the others 1.
    # (shell_pipes has since been split into eight groups, each under ~120 s:
    # docs/dev/verify-ladder.md.) A new or renamed group re-configures by itself.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                 ${CMAKE_CURRENT_SOURCE_DIR}/run_tests.py)
    file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/run_tests.py _velo_group_lines
         REGEX "^        \\(\"[a-z_]+\", ")
    set(_velo_system_groups)
    foreach(_line IN LISTS _velo_group_lines)
        string(REGEX REPLACE "^        \\(\"([a-z_]+)\", .*$" "\\1" _g "${_line}")
        list(APPEND _velo_system_groups ${_g})
    endforeach()
    set(_velo_system_long shell_pipes shell_pipes_vm_a shell_pipes_vm_b
                                  shell_pipes_vm_c shell_pipes_vm_d
                                  shell_pipes_vm_e shell_sessions shell_rss
                                  cores nesting_limit)
    set(_velo_system_wide cores codegen_parity)
    # An MSVC build compiles emitted C with cl (systest/msvc.py): the CRT of
    # the runtime libraries the tests link, and the package directories the
    # programs' own libraries live in (vcpkg's, CUDA's), `|`-separated so
    # each stays ONE argument.
    set(_velo_msvc_inc "")
    set(_velo_msvc_lib "")
    set(_velo_msvc_path "")
    set(_velo_msvc_crt "")
    if(MSVC)
        set(_velo_msvc_crt "--msvc-crt=$<IF:$<CONFIG:Debug>,/MDd,/MD>")
        if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
            set(_vp "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
            list(APPEND _velo_msvc_inc "${_vp}/include")
            list(APPEND _velo_msvc_lib "$<IF:$<CONFIG:Debug>,${_vp}/debug/lib,${_vp}/lib>")
            list(APPEND _velo_msvc_path "$<IF:$<CONFIG:Debug>,${_vp}/debug/bin,${_vp}/bin>")
        endif()
        if(VELO_HAVE_CUDA)
            get_filename_component(_vc "${CUDA_DRIVER_LIBRARY}" DIRECTORY)
            list(APPEND _velo_msvc_inc "${CUDA_INCLUDE_DIR}")
            list(APPEND _velo_msvc_lib "${_vc}")
        endif()
        if(VELO_HAVE_OPENCL)
            get_filename_component(_vo "${OPENCL_LIBRARY}" DIRECTORY)
            list(APPEND _velo_msvc_inc "${OPENCL_INCLUDE_DIR}")
            list(APPEND _velo_msvc_lib "${_vo}")
        endif()
        string(JOIN "|" _velo_msvc_inc ${_velo_msvc_inc})
        string(JOIN "|" _velo_msvc_lib ${_velo_msvc_lib})
        string(JOIN "|" _velo_msvc_path ${_velo_msvc_path})
    endif()
    file(WRITE ${CMAKE_BINARY_DIR}/system_groups_registered.txt "")
    # THE SMOKE TIER (gitea #1951): each group named here gets a second case
    # system_<group>_smoke that runs only its rows of tools/smoke_cases.tsv
    # (the lane and landing ladders); system_<group> runs it whole.
    set(_velo_system_smoke codegen_parity)
    set(_velo_system_entries ${_velo_system_groups})
    foreach(_g IN LISTS _velo_system_smoke)
        list(APPEND _velo_system_entries "${_g}:smoke")
    endforeach()
    foreach(_e IN LISTS _velo_system_entries)
        if(_e MATCHES "^(.*):smoke$")
            set(_g ${CMAKE_MATCH_1})
            set(_name system_${_g}_smoke)
            set(_smoke 1)
        else()
            set(_g ${_e})
            set(_name system_${_g})
            set(_smoke 0)
        endif()
        add_test(
            NAME ${_name}
            COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/run_tests.py
                    $<TARGET_FILE:velo>
                    # For the codegen-parity suite: compile each example's --emit-c
                    # output and match its result against the interpreter.
                    --cc=${CMAKE_C_COMPILER}
                    --include=${CMAKE_SOURCE_DIR}/include
                    --libs=${VELO_RUNTIME_ARCHIVES_LIST}
                    # Without libffi the VM cannot call C, so the runner skips the
                    # cases that reach the platform through the `math` module.
                    --have-ffi=${VELO_HAVE_FFI}
                    # …and likewise for the optional sqlite3 system library, which
                    # the `sqlite3` module binds and which velo never links itself.
                    --have-sqlite3=${VELO_HAVE_SQLITE3}
                    # …and for OpenSSL, which the `tls` module's C shim
                    # (velo/tls.h, gitea #126) needs. Unlike sqlite3, velo DOES
                    # link this one — the shim is velo's own C — so a miss means
                    # the shim's not-supported arm was compiled and there is no
                    # handshake to test.
                    --have-tls=${VELO_HAVE_TLS}
                    # …and for CUDA (gitea #426): libcuda + libnvrtc + the
                    # headers. Bound through `@extern` like sqlite3, never linked
                    # by velo; the program's own probe still exits 77 on a box
                    # whose driver finds no GPU.
                    --have-cuda=${VELO_HAVE_CUDA}
                    # …and for OpenCL (gitea #1698): the ICD loader + <CL/cl.h>.
                    --have-opencl=${VELO_HAVE_OPENCL}
                    # …and for the ptrie node pool (VELO_PTRIE_HEAP): the malloc
                    # build never reads VELO_PTRIE_RESERVE_GB, so the rows that
                    # expect its bad-value warning skip there.
                    --have-ptrie-heap=$<BOOL:${VELO_PTRIE_HEAP}>
                    # The RUNTIME's own optional link row (DEC-T6-5(a)), which
                    # `velo --link-libs` prints only for a program whose emitted C
                    # actually reaches the tensor kernel funnel (the --link-libs
                    # REFINEMENT) — not for every program, since T6-4-2 measured
                    # that taxing a tensor-free one with a delegate it never
                    # calls was the wrong default. The --link-libs rows assert
                    # exact output, so they have to know the SPELLING either way;
                    # `;`-separated bare names, empty on a default build.
                    --runtime-libs=${VELO_CBLAS_NAME}
                    # And which CAGE the children get. A CBLAS-linked runtime
                    # reserves > 4 GiB of address space in an ELF constructor, so
                    # RLIMIT_AS kills every compiled program before `main`; the
                    # runner switches to a cgroup RSS cap of the same size. The
                    # build knows this, so the build says it — a sniff of the
                    # --libs list would be a second, laxer copy of the fact.
                    --rss-cage=${VELO_HAVE_CBLAS}
                    # macOS has neither cgroups nor RLIMIT_AS: the children
                    # run under the footprint watchdog (tools/macos_cage.c).
                    $<$<PLATFORM_ID:Darwin>:--footprint-cage=$<TARGET_FILE:macos_cage>>
                    # The -L `velo --link-libs` prints ahead of -lssl when
                    # OpenSSL is off the compiler's own path (empty if not).
                    --tls-libdir=${VELO_TLS_LIB_DIR}
                    ${_velo_msvc_crt}
                    "--msvc-include=${_velo_msvc_inc}"
                    "--msvc-libdirs=${_velo_msvc_lib}"
                    "--msvc-path=${_velo_msvc_path}"
                    # The whole group (or its smoke rows), whatever
                    # VELO_TEST_SMOKE the shell exports (gitea #1951).
                    --smoke=${_smoke}
                    --groups=${_g}
        )
        set(_timeout 600)
        if(_g IN_LIST _velo_system_long)
            set(_timeout 1200)
        endif()
        set(_procs 1)
        if(_g IN_LIST _velo_system_wide)
            set(_procs 2)
        endif()
        set_tests_properties(${_name} PROPERTIES
                             TIMEOUT ${_timeout} PROCESSORS ${_procs})
        # The CUDA and OpenCL examples run on the GPU here where CMake found
        # them (codegen_parity.py's NATIVE_NEEDS_CUDA / _OPENCL): one GPU
        # user at a time.
        if(_g STREQUAL "codegen_parity" AND (VELO_HAVE_CUDA OR
                                             VELO_HAVE_OPENCL))
            set_tests_properties(${_name} PROPERTIES RESOURCE_LOCK gpu)
        endif()
        if(_smoke EQUAL 0)
            file(APPEND ${CMAKE_BINARY_DIR}/system_groups_registered.txt "${_g}\n")
        endif()
    endforeach()
    # POSIX only: the guard is a shell script (a Windows configure has no sh).
    if(UNIX)
        add_test(
            NAME system_groups_registered
            COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_system_groups.sh
                    ${CMAKE_SOURCE_DIR} ${CMAKE_BINARY_DIR}
        )
        set_tests_properties(system_groups_registered PROPERTIES TIMEOUT 120)
        # tools/check_system_groups.sh's own rows: a group with no case, a case
        # with no group, a name registered twice, and the clean case.
        add_test(
            NAME system_groups_tooling
            COMMAND sh ${CMAKE_SOURCE_DIR}/tools/check_system_groups_selftest.sh
        )
        set_tests_properties(system_groups_tooling PROPERTIES TIMEOUT 120)
    endif()
    # The loaded-host retry's own rules; Python only, no velo binary.
    add_test(
        NAME system_retry_tooling
        COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/retry_selftest.py
    )
    set_tests_properties(system_retry_tooling PROPERTIES TIMEOUT 120)
    # systest/msvc.py reads the vcpkg/CUDA/OpenCL dirs from a build's
    # CMakeCache.txt for tools/parity.py (gitea #1716); Python only.
    add_test(
        NAME msvc_cache_tooling
        COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/msvc_cache_selftest.py
    )
    set_tests_properties(msvc_cache_tooling PROPERTIES TIMEOUT 120)
else()
    message(STATUS "Python3 not found — skipping the system_<group> ctest registration")
endif()

# The two httpbench smokes run `velo` directly (no sh), so they run on Windows
# too: the in-process server and clients over loopback.
#
# THE HTTP LOAD GENERATOR'S LOOPBACK SMOKE (gitea #160). With no argument
# apps-velo/httpbench.velo starts the stdlib http server in-process on an
# EPHEMERAL port (a Chan[int] ready signal -- no port literal, nothing for
# loopback_ports_unique to track), drives 4 clients x 25 requests through
# `httpclient`, and exits 0 only when every one answered 2xx. This gates
# the EXIT STATUS and nothing else: its output is timing-free and the
# numbers `httpbench --self` prints are never read by a test (CLAUDE.md's
# bench rule). The VM runs it here; apps_velo_codegen_parity runs the
# native build of the same program.
add_test(
    NAME httpbench_smoke
    COMMAND $<TARGET_FILE:velo> --quiet ${CMAKE_SOURCE_DIR}/apps-velo/httpbench.velo
)
set_tests_properties(httpbench_smoke PROPERTIES TIMEOUT 300)

# THE SAME OVER TLS, KEEP-ALIVE (gitea #160 pass 2): the in-process TLS
# server with the checked-in fixture certificate, 3 clients x 7 requests
# each through a `client_session` (a pooled, reused TLS connection per
# client). `--smoke` prints one timing-free line; the exit status is the
# gate. Skipped without a TLS backend (the module then has nothing to
# shake hands with) or without libffi (the VM reaches the module's shim
# through @extern).
if(VELO_HAVE_TLS AND VELO_HAVE_FFI)
    add_test(
        NAME httpbench_tls_smoke
        COMMAND $<TARGET_FILE:velo> --quiet
                ${CMAKE_SOURCE_DIR}/apps-velo/httpbench.velo
                --ka --smoke --self-tls
                ${CMAKE_SOURCE_DIR}/tests/fixtures/tls/localhost.cert.pem
                ${CMAKE_SOURCE_DIR}/tests/fixtures/tls/localhost.key.pem 3 7
    )
    set_tests_properties(httpbench_tls_smoke PROPERTIES TIMEOUT 300)
endif()

# Every examples/*.velo must emit native C — the over-decline invariant of
# backlog #33. Complements the parity suite above: on POSIX it needs only the
# velo binary + sh (no compiler/Python), globs ALL of examples/ (catches an
# example not wired into the parity list), and fails on the DECLINE class
# rather than miscompile/divergence. A shell script on POSIX; on an MSVC build its Python
# twin, tools/count_native.py, under the same two names.
if(MSVC AND Python3_Interpreter_FOUND)
    foreach(_pair "examples_lower_natively:examples"
                  "apps_velo_lower_natively:apps-velo")
        string(REPLACE ":" ";" _pair "${_pair}")
        list(GET _pair 0 _name)
        list(GET _pair 1 _dir)
        add_test(NAME ${_name}
                 COMMAND ${Python3_EXECUTABLE}
                         ${CMAKE_SOURCE_DIR}/tools/count_native.py
                         $<TARGET_FILE:velo> ${CMAKE_SOURCE_DIR}/${_dir})
        set_tests_properties(${_name} PROPERTIES TIMEOUT 600)
    endforeach()
endif()
# The UNIX-only rows live in system_<area>.cmake, included in the order they
# were registered (ctest lists tests in registration order).
if(UNIX)
    include(${CMAKE_CURRENT_SOURCE_DIR}/system_apps.cmake)
    include(${CMAKE_CURRENT_SOURCE_DIR}/system_generated.cmake)
    include(${CMAKE_CURRENT_SOURCE_DIR}/system_perf.cmake)
    include(${CMAKE_CURRENT_SOURCE_DIR}/system_parity.cmake)
    include(${CMAKE_CURRENT_SOURCE_DIR}/system_link.cmake)
    include(${CMAKE_CURRENT_SOURCE_DIR}/system_gates.cmake)
    include(${CMAKE_CURRENT_SOURCE_DIR}/system_tooling.cmake)
    include(${CMAKE_CURRENT_SOURCE_DIR}/system_sanitizers.cmake)
    include(${CMAKE_CURRENT_SOURCE_DIR}/system_velofmt.cmake)
endif()

# THE CUDA GATE on Windows: tools/cuda_gate.sh's VM legs (exact values, and
# the cubin leg) in Python, since a Windows configure has no sh; the same
# expected lines (tests/system/scripts/cuda_gate.expected).
if(WIN32 AND Python3_Interpreter_FOUND)
    add_test(
        NAME cuda_gate
        COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/cuda_gate_win.py
                $<TARGET_FILE:velo> ${VELO_HAVE_CUDA}
    )
    set_tests_properties(cuda_gate PROPERTIES
                         SKIP_RETURN_CODE 77 TIMEOUT 900
                         RESOURCE_LOCK gpu)
    # tools/opencl_gate.sh's VM legs the same way (gitea #1698).
    add_test(
        NAME opencl_gate
        COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/opencl_gate_win.py
                $<TARGET_FILE:velo> ${VELO_HAVE_OPENCL}
    )
    set_tests_properties(opencl_gate PROPERTIES
                         SKIP_RETURN_CODE 77 TIMEOUT 1800
                         RESOURCE_LOCK gpu)
endif()

# THE SODIUM_UPSTREAM GATE on MSVC (system_gates.cmake has the UNIX one, the
# same script under a memory cage): upstream's tests against the vendored
# libsodium as cl builds it, through the .cmake script, since a Windows
# configure has no sh. Offline it prints SKIP and skips.
if(MSVC)
    add_test(
        NAME sodium_upstream
        COMMAND ${CMAKE_COMMAND}
                -DVELO_ROOT=${CMAKE_SOURCE_DIR}
                -DVELO_LIB=$<TARGET_FILE:velo_lib>
                -DWORK=${CMAKE_BINARY_DIR}/sodium_upstream
                -DGENERATOR=${CMAKE_GENERATOR}
                -DPLATFORM=${CMAKE_GENERATOR_PLATFORM}
                -DC_COMPILER=${CMAKE_C_COMPILER}
                -DCONFIG=$<CONFIG>
                -P ${CMAKE_SOURCE_DIR}/tools/sodium_upstream.cmake
    )
    set_tests_properties(sodium_upstream PROPERTIES
                         SKIP_REGULAR_EXPRESSION "sodium_upstream: SKIP"
                         TIMEOUT 1800)
endif()

# The bench harness EXECUTION gate on Windows (the UNIX one above runs it
# through tools/bench_lang_gate.sh, and a Windows configure has no sh). Same
# contract: the exit status only, never a timing; registered whenever the
# harness is built, else (with Python) skipping 77 visibly. On MSVC it also
# proves the harness declares no host @extern the image's .def does not export.
# VELO_BUILD_BENCH is read from the cache here, before the top-level option()
# runs; its OFF default is what an unset value reads as.
if(WIN32)
    if(VELO_BUILD_BENCH AND MSVC AND Python3_Interpreter_FOUND)
        # Its native column compiles with cl: started through the launcher
        # (systest/msvc.py), which gives it cl's environment, the vcpkg DLL
        # directory on PATH and the Job-object cage.
        set(_velo_bench_dll "")
        if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
            set(_vp "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
            set(_velo_bench_dll
                "$<IF:$<CONFIG:Debug>,${_vp}/debug/bin,${_vp}/bin>")
        endif()
        add_test(NAME bench_lang_eval_runs
                 COMMAND ${Python3_EXECUTABLE} -m systest.msvc
                         --path=${_velo_bench_dll} --exec
                         $<TARGET_FILE:bench_lang_eval> --quick)
        set_tests_properties(bench_lang_eval_runs PROPERTIES
            ENVIRONMENT_MODIFICATION
            "PYTHONPATH=path_list_prepend:${CMAKE_CURRENT_SOURCE_DIR}")
    elseif(VELO_BUILD_BENCH)
        add_test(NAME bench_lang_eval_runs
                 COMMAND $<TARGET_FILE:bench_lang_eval> --quick)
    elseif(Python3_Interpreter_FOUND)
        add_test(NAME bench_lang_eval_runs
                 COMMAND ${Python3_EXECUTABLE} -c
                         "print('bench_lang_eval_runs: VELO_BUILD_BENCH is OFF, skipping'); raise SystemExit(77)")
    endif()
    if(TEST bench_lang_eval_runs)
        set_tests_properties(bench_lang_eval_runs PROPERTIES
                             SKIP_RETURN_CODE 77 TIMEOUT 900
                             PROCESSORS 2)
    endif()
endif()

# macOS: the tooling gates (each runs a tools/ script) assume GNU coreutils,
# sed, find and grep. Homebrew's GNU names go first on their PATH; the
# programs under test keep the host's own tools.
if(APPLE)
    set(_velo_gnubin "")
    find_program(VELO_BREW brew HINTS /opt/homebrew/bin /usr/local/bin)
    if(VELO_BREW)
        execute_process(COMMAND ${VELO_BREW} --prefix
                        OUTPUT_VARIABLE _velo_brew_prefix
                        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    endif()
    foreach(_pkg coreutils gnu-sed findutils grep)
        set(_dir "${_velo_brew_prefix}/opt/${_pkg}/libexec/gnubin")
        if(_velo_brew_prefix AND IS_DIRECTORY "${_dir}")
            list(APPEND _velo_gnubin "PATH=path_list_prepend:${_dir}")
        else()
            message(STATUS "macOS: no GNU ${_pkg} (brew install coreutils "
                           "gnu-sed findutils grep): the tooling gates that "
                           "need it fail")
        endif()
    endforeach()
    if(_velo_gnubin)
        get_directory_property(_velo_tests TESTS)
        foreach(_t IN LISTS _velo_tests)
            # system_<group> is a run_tests.py group, the programs under test;
            # every other test here is a tools/ gate.
            if(NOT _t MATCHES "^system_")
                set_property(TEST ${_t} APPEND PROPERTY
                             ENVIRONMENT_MODIFICATION ${_velo_gnubin})
            endif()
        endforeach()
    endif()
endif()

# The ptrie key-shape bench (gitea #1464): bench_ptrie_shapes checks
# every answer of every shape against a sorted oracle and exits 1 on a
# wrong one; --teeth plants a wrong value in each shape and exits 0 only
# when every one is caught. This gates those EXIT STATUSES only, at the
# --gate size (seconds, a few MB), never a timing. The binary is run
# directly (no sh), so the case runs on every platform, MSVC included;
# without a bench build it prints SKIP and is reported skipped.
if(VELO_BUILD_BENCH)
    add_test(NAME bench_ptrie_shapes_runs
             COMMAND $<TARGET_FILE:bench_ptrie_shapes> --gate)
    add_test(NAME bench_ptrie_shapes_teeth
             COMMAND $<TARGET_FILE:bench_ptrie_shapes> --gate --teeth
                     -k words,u64)
    set_tests_properties(bench_ptrie_shapes_runs bench_ptrie_shapes_teeth
                         PROPERTIES TIMEOUT 600)
else()
    foreach(_case bench_ptrie_shapes_runs bench_ptrie_shapes_teeth)
        add_test(NAME ${_case}
                 COMMAND ${CMAKE_COMMAND} -E echo
                         "SKIP: no bench_ptrie_shapes (configure with -DVELO_BUILD_BENCH=ON)")
        set_tests_properties(${_case} PROPERTIES
                             SKIP_REGULAR_EXPRESSION "SKIP: no bench_ptrie_shapes")
    endforeach()
endif()

# The nightly label (gitea #962): tools/nightly_set.txt.
velo_label_nightly()
