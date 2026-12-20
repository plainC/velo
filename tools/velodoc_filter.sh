#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Doxygen INPUT_FILTER wrapper for *.velo (gitea #54 slice b). The Doxyfile's
# FILTER_PATTERNS invokes this as `<this> <input-file>` and captures stdout
# as that file's content, as far as doxygen is concerned.
#
# The real work is tools/velodoc_filter.awk, which needs
# tools/api_doc_adjacency.awk's shared comment-adjacency rule loaded FIRST
# (a second `-f`, not a re-inlined copy — see that file's header for why).
# Both are resolved relative to THIS script, not to doxygen's working
# directory, so the filter works regardless of where `doxygen` is invoked
# from.
set -eu

self=$(cd "$(dirname "$0")" && pwd)
exec awk -f "$self/api_doc_adjacency.awk" -f "$self/velodoc_filter.awk" "$1"
