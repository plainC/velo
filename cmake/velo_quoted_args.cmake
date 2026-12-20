# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# velo_c_quoted_args(<out> <item>...): the items as ONE compile-definition
# string a harness pastes into a shell or cmd.exe command line, each item
# in double quotes (`\"a b\" \"-lm\"`), so a path with a space stays one
# word on the link line; empty items are dropped. src/CMakeLists.txt builds its
# `_ARGS`/`_LINK` variables with it; their `_LIST` twins are `;`-separated
# for a tool argument, which CMake quotes itself.
function(velo_c_quoted_args out)
    set(_q "")
    foreach(_item IN LISTS ARGN)
        if(NOT _item STREQUAL "")
            string(APPEND _q " \\\"${_item}\\\"")
        endif()
    endforeach()
    string(STRIP "${_q}" _q)
    set(${out} "${_q}" PARENT_SCOPE)
endfunction()
