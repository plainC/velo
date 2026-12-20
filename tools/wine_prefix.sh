# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# shellcheck shell=sh
# The wine prefix for a build dir, created and initialised ONCE under a lock.
# SOURCE this (after scratch_root.sh), then:
#
#     velo_wine_prefix "$win"   # sets `prefix` and `hash`, exports WINEPREFIX
#
# WHY. The prefix is keyed on a hash of the build dir, so win_unit_tests.sh,
# win_system_tests.sh and win_exports_def.sh of one clone share it. Two gates
# running wine's first-run creation and `reg add` on a fresh prefix at once
# race and can leave it broken (OpenSSL "reason(36)" in test_tls_shim.exe). So
# the first caller takes an flock on `$prefix.lock`, builds the prefix and
# writes the marker; the others wait on the lock, see the marker and go on.
# Sets `prefix` and `hash` (the log names of the gates embed it).
# The marker also records the crash-dialog setting (winedbg --auto still
# prints the backtrace without a dialog on the desktop).
#
# The lock fd is closed for wine itself: wineserver outlives its caller and
# would otherwise hold the lock past the setup. A `timeout` kill of a slow
# first `reg add` can release the lock while wine children still work.

# Wine never sees the user's display: an inherited DISPLAY/WAYLAND_DISPLAY on a
# locked or sleeping screen hangs the console tests. Every gate calls this
# before its first wine run.
velo_wine_prefix() {
    unset DISPLAY WAYLAND_DISPLAY
    hash=$(printf '%s' "$1" | sha256sum | cut -c1-12)
    prefix="$VELO_SCRATCH/velowine-$hash"
    export WINEPREFIX="$prefix"
    export WINEDEBUG=-all
    [ -f "$prefix/.velo-no-crash-dialog" ] && return 0
    mkdir -p "$prefix"
    (
        flock 9
        [ -f "$prefix/.velo-no-crash-dialog" ] && exit 0
        if timeout 120 wine64 reg add 'HKCU\Software\Wine\WineDbg' \
            /v ShowCrashDialog /t REG_DWORD /d 0 /f >/dev/null 2>&1 9>&-; then
            : >"$prefix/.velo-no-crash-dialog"
        fi
    ) 9>"$prefix.lock"
}
