# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Preloaded by run_tests.py's parity_subprocess_*_fault rows: the kernel gives a
# pipe no read failure to ask for, so this makes one. POSIX-only: test_launcher_
# faults does the Windows side with its own seam.
add_library(velo_stream_fault SHARED velo_stream_fault.c)
velo_test_dylib(velo_stream_fault)
set_target_properties(velo_stream_fault PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
