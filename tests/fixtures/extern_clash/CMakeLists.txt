# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# A dlopened library whose own functions carry compiler-internal names
# (run_tests.py's parity_extern_name_clash). Its calls to them go through the
# PLT, so on ELF they bind to the executable first when it exports those names.
# POSIX-only: a PE image binds its own calls itself, so Windows has no such clash.
add_library(velo_extern_clash SHARED velo_extern_clash.c)
velo_test_dylib(velo_extern_clash)
# The cases name it `lib*.so` on every POSIX host, so macOS builds it under
# that name too (dyld opens a dylib by any name).
if(APPLE)
    set_target_properties(velo_extern_clash PROPERTIES SUFFIX ".so")
endif()
set_target_properties(velo_extern_clash PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
# -O0: an optimizer that assumes no interposition would inline the calls away.
target_compile_options(velo_extern_clash PRIVATE -O0)
configure_file(velo_extern_clash.h
               ${CMAKE_CURRENT_BINARY_DIR}/velo_extern_clash.h COPYONLY)
