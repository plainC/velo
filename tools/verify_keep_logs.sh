# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Sourced by tools/verify.sh (and its selftest). verify.sh deletes its per-run
# logs on every exit path, so a red rung's log would be gone by the time the
# message that names it is read; a failed run copies them here first.
#
# verify_keep_failed_logs <dir> <kind>=<log> ...
#   copies each non-empty <log> to <dir>/verify-failed.<kind>.log, replacing
#   the previous failure's copy. A run that starts clears them
#   (verify_clear_failed_logs), so a kept log is always the latest failure.
verify_keep_failed_logs() {
    vkl_dir=$1
    shift
    for vkl_kv in "$@"; do
        vkl_kind=${vkl_kv%%=*}
        vkl_src=${vkl_kv#*=}
        if [ -s "$vkl_src" ] && [ ! -d "$vkl_dir" ]; then
            echo "verify: $vkl_dir does not exist; $vkl_kind log tail:" >&2
            tail -n 30 "$vkl_src" >&2
        elif [ -s "$vkl_src" ]; then
            cp "$vkl_src" "$vkl_dir/verify-failed.$vkl_kind.log" 2>/dev/null ||
                true
        fi
    done
}

verify_clear_failed_logs() {
    rm -f "$1"/verify-failed.build.log "$1"/verify-failed.ctest.log \
        "$1"/verify-failed.tidy.log
}
