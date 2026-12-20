#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE MULTI-UNIT LINK GATE (H2). Registered as the ctest case
# `emit_units_link_together`.
#
# `velo_cg_fault_site()`'s linkage is decided PER EMIT MODE, by who reads it:
# external for `--emit-c` (the appended host driver, a different TU), `static`
# for `--emit-lib` (the `@export` wrapper, same TU), and not emitted at all for
# `--emit-module` (no reader anywhere). The name is fixed — the emitter picks
# it and no author can move it — so before that split, any two fallible
# generated units were a duplicate definition and `ld` refused.
#
# THE MODULE ARM PINS ITSELF: tests/integration/test_shell_velo_command links
# vprobe and vfault, and it simply does not build if that arm regresses. THE
# LIBRARY ARM HAD NO SUCH PIN, and that is why this script exists — measured,
# reverting the `static` back to external left the WHOLE suite green, because
# nothing else in the tree ever links an `--emit-lib` unit beside another unit
# carrying the accessor. This gate builds exactly that combination:
#
#   prog.o  = `--emit-c` over a fallible program + tests/system/codegen_driver.c
#             (so it carries the EXTERNAL accessor and the `main`)
#   lib.o   = `--emit-lib` over a fallible `@export` task
#             (so it carries the accessor its wrapper reads)
#
# and links them into one binary. With the library arm external that link is
# `multiple definition of velo_cg_fault_site`. It then RUNS the binary and
# checks the program's output, because a link that succeeded while dropping a
# definition would still produce a binary — and `--emit-c` exiting 0 on C that
# does not compile is this project's recorded reason an emission check cannot
# stand in for a build.
#
# The compile flags come from tools/codegen_parity.cflags, the ONE file every
# harness that compiles generated C reads (H1), so this gate can be neither
# laxer nor stricter than the parity suite.
#
# Usage: emit_link_gate.sh <velo-binary> <velo-source-root> <include-dir> <runtime-libs>
#        <runtime-libs> is a ;-separated list, as CMake spells one.
# ENV:   VELO_EMIT_LINK_MEM_KB  memory cap per compile/link/run step — RSS
#                               under the cgroup cage, address space under
#                               the `ulimit -v` fallback (tools/memcap.sh)
#                               (default 2097152)
#        VELO_EMIT_LINK_SECS    per-step wall clock (default 120)
set -eu

velo=$1
root=$2
incdir=$3
libs=$4

[ -x "$velo" ] || {
    echo "emit_link_gate: no velo binary at $velo (cmake --build build)" >&2
    exit 2
}
[ -f "$root/tools/codegen_parity.cflags" ] || {
    echo "emit_link_gate: no $root/tools/codegen_parity.cflags" >&2
    exit 2
}
[ -f "$root/tests/system/codegen_driver.c" ] || {
    echo "emit_link_gate: no $root/tests/system/codegen_driver.c" >&2
    exit 2
}

. "$(dirname "$0")/memcap.sh"

mem_kb=${VELO_EMIT_LINK_MEM_KB:-2097152}
secs=${VELO_EMIT_LINK_SECS:-120}
velo_memcap_require_kb "$mem_kb" VELO_EMIT_LINK_MEM_KB
# ...and the cage must be LEGAL for this binary — see tools/memcap.sh.
velo_memcap_guard_binary "$velo"

cc=${CC:-cc}
command -v "$cc" >/dev/null 2>&1 || {
    echo "emit_link_gate: no C compiler ($cc) on PATH" >&2
    exit 2
}

# /var/tmp, not /tmp: object files and a linked binary are build artefacts, and
# build artefacts on the tmpfs are what killed a session on 2026-08-14.
sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_emit_link_XXXXXX") ||
    exit 2
trap 'rm -rf "$sandbox"' EXIT
trap 'rm -rf "$sandbox"; exit 130' INT
trap 'rm -rf "$sandbox"; exit 143' TERM

# The ONE flags file, read at RUN time (H1) rather than baked here.
cflags=$(grep -v '^#' "$root/tools/codegen_parity.cflags" | tr '\n' ' ')

fail() {
    echo "emit_link_gate: FAIL — $1" >&2
    [ -f "$sandbox/step.log" ] && cat "$sandbox/step.log" >&2
    exit 1
}

# THE CAGE IS THE CGROUP'S where a session bus exists. This gate LINKS AND
# RUNS units against velo_lang_rt, so under -DVELO_TENSOR_ACCEL=ON each one
# carries OpenBLAS's > 4 GiB pre-`main` address-space reservation and none
# could start under RLIMIT_AS (measured; tools/memcap.sh).
step() {
    velo_memcap_run_capped "$sandbox/.rc" "$mem_kb" "$secs" "$1" \
        >"$sandbox/step.log" 2>&1
}

# BOTH PROGRAMS ARE FALLIBLE, which is the whole precondition: the accessor is
# emitted only when `velo__status` is. A division by a VARIABLE is what makes
# them so — a constant divisor folds and the emitter threads no latch, which
# would leave this gate linking two units that carry nothing.
cat >"$sandbox/prog.velo" <<'EOF'
"""An `--emit-c` program that is fallible and prints a known line."""

task main() -> int:
    """Divide by a variable (fallible) and report."""
    mut divisor: int = 3
    print(81 // divisor)
    return 0
EOF

cat >"$sandbox/mathkit.velo" <<'EOF'
"""An `--emit-lib` unit that is fallible and exports one task."""

@export
task quotient(a: int, b: int) -> int:
    """Divide, which can fault — so this unit carries the fault-site table."""
    return a // b
EOF

step "$velo --emit-c $sandbox/prog.velo > $sandbox/prog_body.c" ||
    fail "--emit-c declined or crashed on the program"
cat "$sandbox/prog_body.c" "$root/tests/system/codegen_driver.c" \
    >"$sandbox/prog.c"

step "$velo --emit-lib --emit-lib-header $sandbox/mathkit.h \
      $sandbox/mathkit.velo > $sandbox/mathkit.c" ||
    fail "--emit-lib declined or crashed on the library"

# The precondition, checked rather than assumed: a gate that silently stopped
# exercising two accessor-carrying units would pass forever.
grep -q 'velo_cg_fault_site' "$sandbox/prog.c" ||
    fail "the --emit-c unit carries no fault-site accessor (not fallible?)"
grep -q 'velo_cg_fault_site' "$sandbox/mathkit.c" ||
    fail "the --emit-lib unit carries no fault-site accessor (not fallible?)"

step "$cc $cflags -I$incdir -I$sandbox -c $sandbox/prog.c -o $sandbox/prog.o" ||
    fail "the --emit-c unit did not compile"
step "$cc $cflags -I$incdir -I$sandbox -c $sandbox/mathkit.c \
      -o $sandbox/mathkit.o" ||
    fail "the --emit-lib unit did not compile"

# THE ASSERTION. With the library arm external this is the duplicate-symbol
# error the whole item is about.
#
# CMake spells a link set with BARE names for system libraries (`m`, `pthread`,
# `dl`) and full paths for targets; `cc` understands only the latter, so the
# bare ones become `-l`. Told apart by the slash, which every generated target
# path has and no system-library name does.
libargs=
for _lib in $(printf '%s' "$libs" | tr ';' ' '); do
    case $_lib in
    */*) libargs="$libargs $_lib" ;;
    *) libargs="$libargs -l$_lib" ;;
    esac
done
step "$cc $sandbox/prog.o $sandbox/mathkit.o -o $sandbox/twounits $libargs" ||
    fail "the two generated units did not LINK into one binary"

step "$sandbox/twounits" || fail "the linked binary did not run"
grep -qx '27' "$sandbox/step.log" ||
    fail "the linked binary printed $(cat "$sandbox/step.log"), not 27"

# ---------------------------------------------------------------------------
# ARM 2 — THE USER-GIVEN SYMBOL PREFIX (`@abi[prefix=…]`).
#
# The constraint H2 left behind. With the fault table's linkage split, the
# binding limit on putting several generated units in one binary became the
# hardcoded `velo_user_` prefix: two units each declaring a top-level
# `task helper(...)` both defined the external symbol `velo_user_helper`, and
# `ld` refused. Measured, not assumed — that is the ONLY `multiple definition`
# such a pair produces, in either `--emit-lib` or `--emit-module` mode, because
# every other user-name family the emitter mints (`velo_new_`, `velo_gen_`,
# `velo_dispatch_`, `velo_cguser_`) has internal linkage.
#
# So the assertion is a pair that collides by NAME and not by SYMBOL: same task
# name, different prefixes, one binary, and BOTH REACHED. Both halves are
# necessary. The link alone would pass against an emitter that had renamed the
# symbols but wired every call to one of them; running both exported entries and
# checking they return their OWN unit's answer is what says the dispatch
# followed the rename.
#
# AND THE NEGATIVE CONTROL IS PART OF THE GATE, not a note about it: the same
# two programs WITHOUT the attribute must still fail to link. That is what keeps
# this arm from going quietly toothless — if the prefix stopped being applied,
# arm 2a fails; if it were somehow applied without being asked for (a default
# that drifted, which would churn every committed artefact), 2b fails. Neither
# direction can pass unnoticed.
abi_pair() {
    # $1 = stem, $2 = the `@abi` line (empty for the control), $3 = the value
    # `helper` adds — distinct per unit, so a call reaching the WRONG unit's
    # helper is a wrong number rather than a coincidence.
    cat >"$sandbox/$1.velo" <<EOF
$2"""A unit whose top-level task name collides with its sibling's."""

task helper(n: int) -> int:
    """The COLLIDING name: both units declare it, at different values."""
    return n + $3

@export
task entry(n: int) -> int:
    """Reached from C; must run THIS unit's helper."""
    return helper(n)
EOF
}

abi_pair alpha '@abi[prefix="alphans"]
' 10
abi_pair beta '@abi[prefix="betans"]
' 20

step "$velo --emit-lib --emit-lib-header $sandbox/alpha.h \
      $sandbox/alpha.velo > $sandbox/alpha.c" ||
    fail "--emit-lib declined or crashed on the alpha unit"
step "$velo --emit-lib --emit-lib-header $sandbox/beta.h \
      $sandbox/beta.velo > $sandbox/beta.c" ||
    fail "--emit-lib declined or crashed on the beta unit"

# The precondition, checked rather than assumed — as above. A prefix that
# silently stopped applying would leave these greps looking at `velo_user_`.
grep -q 'alphans_helper' "$sandbox/alpha.c" ||
    fail "the alpha unit does not carry its @abi prefix (still velo_user_?)"
grep -q 'betans_helper' "$sandbox/beta.c" ||
    fail "the beta unit does not carry its @abi prefix (still velo_user_?)"

# The stem-derived `@export` name is a DIFFERENT axis and must be untouched by
# the prefix: it is what the host calls, and `velo_module_<stem>` shares the
# rule. Checked here so a change that "unified" the two axes is caught.
grep -q 'alpha_entry' "$sandbox/alpha.c" ||
    fail "the @export wrapper is not <stem>_<task> any more"

cat >"$sandbox/abi_host.c" <<'EOF'
/* A C host that calls BOTH units. If the prefix did not separate them this
 * file never links; if it separated the symbols but not the calls, the values
 * are wrong. */
#include <stdio.h>

#include "alpha.h"
#include "beta.h"

int
main(void)
{
    velo_export_err_t e = {0};
    if (!alpha_init() || !beta_init()) {
        printf("init failed\n");
        return 1;
    }
    int64_t a = alpha_entry(1, &e);
    int64_t b = beta_entry(1, &e);
    beta_fini();
    alpha_fini();
    printf("%lld %lld\n", (long long)a, (long long)b);
    return 0;
}
EOF

step "$cc $cflags -I$incdir -I$sandbox -c $sandbox/alpha.c \
      -o $sandbox/alpha.o" || fail "the alpha unit did not compile"
step "$cc $cflags -I$incdir -I$sandbox -c $sandbox/beta.c \
      -o $sandbox/beta.o" || fail "the beta unit did not compile"
step "$cc $cflags -I$incdir -I$sandbox -c $sandbox/abi_host.c \
      -o $sandbox/abi_host.o" || fail "the two-unit C host did not compile"

# 2a — THE ASSERTION. Before `@abi` this link was
# `multiple definition of velo_user_helper`.
step "$cc $sandbox/alpha.o $sandbox/beta.o $sandbox/abi_host.o \
      -o $sandbox/twoprefixes $libargs" ||
    fail "two units with colliding task names and distinct prefixes did not LINK"

step "$sandbox/twoprefixes" || fail "the two-prefix binary did not run"
grep -qx '11 21' "$sandbox/step.log" ||
    fail "the two-prefix binary printed $(cat "$sandbox/step.log"), not '11 21'\
 — each @export must reach its OWN unit's helper"

# 2b — THE NEGATIVE CONTROL. The same pair with no `@abi` still collides, so
# arm 2a is testing the attribute rather than something that became true on its
# own. Emitted into their own names so 2a's objects stay untouched.
abi_pair plainx '' 10
abi_pair plainy '' 20
step "$velo --emit-lib --emit-lib-header $sandbox/plainx.h \
      $sandbox/plainx.velo > $sandbox/plainx.c" ||
    fail "--emit-lib declined on the unattributed control unit"
step "$velo --emit-lib --emit-lib-header $sandbox/plainy.h \
      $sandbox/plainy.velo > $sandbox/plainy.c" ||
    fail "--emit-lib declined on the unattributed control unit"
grep -q 'velo_user_helper' "$sandbox/plainx.c" ||
    fail "the unattributed unit does not carry the DEFAULT prefix any more"
step "$cc $cflags -I$incdir -I$sandbox -c $sandbox/plainx.c \
      -o $sandbox/plainx.o" || fail "the control unit did not compile"
step "$cc $cflags -I$incdir -I$sandbox -c $sandbox/plainy.c \
      -o $sandbox/plainy.o" || fail "the control unit did not compile"
# A main of its own: Apple's ld stops at an undefined `_main` before it
# reports the duplicate this control is about.
printf 'int main(void) { return 0; }\n' >"$sandbox/control_main.c"
step "$cc -c $sandbox/control_main.c -o $sandbox/control_main.o" ||
    fail "the control's main did not compile"
if step "$cc $sandbox/plainx.o $sandbox/plainy.o $sandbox/control_main.o \
      -o $sandbox/collide $libargs"
then
    fail "two unattributed units with a colliding task name LINKED — the\
 control has stopped colliding, so arm 2a proves nothing"
fi
# GNU ld says `multiple definition`, Apple's ld `duplicate symbol`.
grep -qE 'multiple definition|duplicate symbol' "$sandbox/step.log" ||
    fail "the control link failed for some reason OTHER than a duplicate\
 symbol; arm 2a's premise is no longer what this gate thinks it is"

echo "emit_link_gate: ok — an --emit-c unit and an --emit-lib unit share a\
 binary, and two @abi-prefixed units with a colliding task name do too"
exit 0
