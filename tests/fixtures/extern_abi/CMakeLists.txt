# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE @extern MARSHALLING TEST LIBRARY (gitea #569 S0,
# docs/extern-marshalling-design.md §4). A real shared library the
# extern_abi_* codegen-parity cases bind by bare soname
# (`lib="libvelo_extern_probe.so"`): the VM dlopens it through the search
# path, the native link names it with -L/-rpath, and both sides call the SAME
# callee -- so the absolute expectations in test_lang_codegen_extern_abi.c pin
# the marshalling, not a libc's answer.
#
# Built on every platform (MinGW/MSVC export through PR_API in the header) so
# the fixture cannot rot on the Windows builds; the cases themselves are
# POSIX-only, like every codegen differential. The header is copied next to
# the library so ONE directory serves -I, -L, -rpath and LD_LIBRARY_PATH
# (tools/parity.sh's VELO_PARITY_LIB_PATH).
add_library(velo_extern_probe SHARED velo_extern_probe.c)
velo_test_dylib(velo_extern_probe)
# The cases name it `lib*.so` on every POSIX host, so macOS builds it under
# that name too (dyld opens a dylib by any name).
if(APPLE)
    set_target_properties(velo_extern_probe PROPERTIES SUFFIX ".so")
endif()
target_compile_definitions(velo_extern_probe PRIVATE VELO_EXTERN_PROBE_BUILD)
set_target_properties(velo_extern_probe PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
configure_file(velo_extern_probe.h
               ${CMAKE_CURRENT_BINARY_DIR}/velo_extern_probe.h COPYONLY)
