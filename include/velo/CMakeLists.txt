# SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
# Copyright (c) 2026 Jukka-Pekka Iivonen
cmake_minimum_required(VERSION 3.21)
project(VeloEngine C)

# Optional: List header files explicitly so they appear cleanly in IDEs (VS/VS Code)
set(VELO_HEADERS
    include/velo/velo.h
    include/velo/types.h
    include/velo/macros.h
    include/velo/velo_config.h
    include/velo/velo_log.h
    include/velo/utils/spsc_queue.h
)
