# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The generator-trace INVARIANTS (gitea #568 S7, docs/generators-design.md
# §7): what a `--trace-gen` stream must satisfy on its own, with no
# expectation file. Read by tools/parity.sh under VELO_PARITY_GEN_CHECK=1,
# over EACH side's raw stdout (before the task-end frees are dropped), so a
# violation both backends share is still caught -- the point of the oracle
# (a both-eager revert agrees with itself under plain parity).
#
#   awk -v faulted=<0|1> -f tools/gen_trace_invariants.awk <stream
#
# prints the FIRST violation as one line and exits 1; exits 0 when the
# stream holds them all. `faulted=1` (the run printed a runtime-error line)
# skips the end-of-stream leak rule: a fault leaves live instances to the
# VM's reaper by design (DEC-568-1 (iii)).
#
# Trace lines are `@g<inst>.<seq>:<ev> <decl>[ <field>=<value>...]`
# (§3.2 as landed, §3.5). The rules:
#
#   (i)   per instance the seq strictly increases, and no event follows its
#         `free`;
#   (ii)  at the end of a run that did not fault, every minted instance has
#         been freed and no free is `why=task-end` (the reaper's free is a
#         LEAK in a run that ended normally); the live count is reported
#         but not bounded (the nesting depth is not in the trace);
#   (iii) a LAZY site: the program prints `lazy-site <decl> <prefix>` right
#         before its `for` (tools/fuzz/gen.velo does, for the sites it
#         builds); the next PARENT=0 mint of <decl> must be `mode=lazy`,
#         and between two of that instance's `yield`s at least one line
#         starting `<prefix>:` (the consumer's body prints unconditionally,
#         first) must appear;
#   (iv)  an EAGER site (`eager-site <decl> <prefix>`): the mint must be
#         `mode=eager`, and no `<prefix>:` line may appear while the
#         instance is live (all its yields are contiguous);
#   (v)   a `fault` or `fail` is the instance's last event before its
#         `free`.
#
# THE GENERATOR'S CONTRACT for markers: a marker binds to the NEXT parent-0
# mint of <decl>, so nothing between the marker and the site may mint the
# same decl at parent 0 -- e.g. an eager collect of the SAME generator in
# the pull's own arguments would take a lazy marker and fail (iii/iv)
# falsely (tools/fuzz/gen.velo's eager-argument shape uses a different
# decl, `gsh(gq(..))`, for that reason).
#
# A site marker whose mint never comes (the program faulted first, or the
# call bound to a None receiver faulted before minting) is not a violation.
function fail(msg) {
    print msg
    bad = 1
    exit 1
}
function ev_parse(line,    s, i, head, rest, n, a) {
    # @g<inst>.<seq>:<ev> <decl>[ ...]
    s = substr(line, 3)
    i = index(s, ":")
    if (i == 0) return 0
    head = substr(s, 1, i - 1)
    rest = substr(s, i + 1)
    n = split(head, a, ".")
    if (n != 2 || a[1] !~ /^[0-9]+$/ || a[2] !~ /^[0-9]+$/) return 0
    E_inst = a[1] + 0
    E_seq = a[2] + 0
    n = split(rest, a, " ")
    if (n < 2) return 0
    E_ev = a[1]
    E_decl = a[2]
    E_mode = ""
    E_parent = ""
    E_why = ""
    for (i = 3; i <= n; i++) {
        if (a[i] ~ /^mode=/) E_mode = substr(a[i], 6)
        else if (a[i] ~ /^parent=/) E_parent = substr(a[i], 8)
        else if (a[i] ~ /^why=/) E_why = substr(a[i], 5)
    }
    return 1
}
BEGIN {
    bad = 0
    live = 0
    maxlive = 0
}
/^(lazy|eager)-site [^ ]+ [^ ]+$/ {
    split($0, m, " ")
    want[m[2]] = (m[1] == "lazy-site") ? "lazy" : "eager"
    wantpfx[m[2]] = m[3]
    next
}
substr($0, 1, 2) == "@g" {
    if (!ev_parse($0)) next
    i = E_inst
    if ((i in lastseq) && E_seq <= lastseq[i])
        fail("(i) @g" i ": seq " E_seq " after seq " lastseq[i])
    lastseq[i] = E_seq
    if (i in freed)
        fail("(i) @g" i ": event '" E_ev "' after its free")
    if ((i in lastev) && (lastev[i] == "fault" || lastev[i] == "fail") &&
        E_ev != "free")
        fail("(v) @g" i ": '" E_ev "' after its " lastev[i])
    lastev[i] = E_ev
    if (E_ev == "mint") {
        minted[i] = E_decl
        live++
        if (live > maxlive) maxlive = live
        if (E_parent == "0" && (E_decl in want)) {
            if (E_mode != want[E_decl])
                fail("(iii/iv) @g" i ": " want[E_decl] "-site " E_decl \
                     " minted mode=" E_mode)
            site[i] = want[E_decl]
            pfx[i] = wantpfx[E_decl]
            delete want[E_decl]
            delete wantpfx[E_decl]
        }
    } else if (E_ev == "yield") {
        if ((i in site) && site[i] == "lazy") {
            if ((i in nyield) && nyield[i] > 0 && !seen[i])
                fail("(iii) @g" i ": lazy " E_decl " yielded twice with no " \
                     pfx[i] ": line between")
            seen[i] = 0
        }
        nyield[i]++
    } else if (E_ev == "free") {
        freed[i] = 1
        live--
        if (E_why == "task-end" && !faulted)
            fail("(ii) @g" i ": " E_decl " freed by the reaper (why=task-end) " \
                 "in a run that did not fault -- a leak")
    }
    next
}
{
    # A program line: credit every live site instance whose prefix it has.
    for (i in site) {
        if ((i in freed) || index($0, pfx[i] ":") != 1) continue
        if (site[i] == "eager")
            fail("(iv) @g" i ": consumer line '" $0 "' while the eager " \
                 "instance is live")
        seen[i] = 1
    }
}
END {
    if (bad) exit 1
    if (!faulted) {
        for (i in minted) {
            if (!(i in freed)) {
                print "(ii) @g" i ": " minted[i] " never freed (live at end)"
                exit 1
            }
        }
    }
    exit 0
}
