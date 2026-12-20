#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/faultmsg_census.sh — the fault-wording census (gitea #544 S2).
#
# include/velo/lang/faultmsg.h is THE table of fixed runtime-fault wordings
# both backends read (docs/fault-convergence-design.md §4.1). This script is
# the structural replacement for "verified by hand": it reads the table and
# both backends' sources and
#
#   FAILS (exit 1) when
#     1. a row of `velo_lang_fault_kind_t`, or a value-baking `_FMT` row, is
#        read by only ONE backend (or by neither) -- a fault one side raises
#        with a wording the other cannot produce; a row that is one-sided BY
#        DESIGN goes in ONE_SIDED below,
#        with its reason;
#     2. a row's fixed wording is spelled as its OWN string literal anywhere in
#        either backend's sources — a second copy that can drift from the row;
#     3. a fixed wording does not fit the message buffers both backends hold
#        (value.h's VELO_LANG_EVAL_ERROR_MAX, read from that one line;
#        cgrt.h's VELO_CG_FAULT_MSG_MAX is defined as it, gitea #606;
#        §5 risk 8);
#     4. a TEXTLESS native latch (gitea #575): a bare `velo_cgfault(` /
#        `velo_cgrt_fault(` / `velo_cgerr_latch(` / `*velo__err = ` site in
#        the runtime headers or an emitter with no message latch beside it
#        (a velo_cgmsg*/velo_cgfault_kind*/velo_cgfault_code_msg/
#        velo_cgfault_adopt/fault_text/`_FMT`/`*_msg(` call from 3 lines above
#        to 12 below) -- a native fault that prints `runtime error` with no
#        message where the VM prints one. A site that is textless BY DESIGN
#        goes in TEXTLESS_OK below as `<file> <function> <count> <reason>`;
#        the count is EXACT, so a new textless site in a listed function
#        fails, and so does a removed one (the slack would hide the next);
#     5. a RUNTIME-formatted native `_FMT` row (a `velo_cgmsgf(`/`_FAULT_NAMED(`
#        argument in a runtime header) whose worst case exceeds the 111 bytes a
#        failed future carries (gitea #612): an async callee called sync would
#        cut it where the VM prints it whole;
#
#   LISTS (never fails)
#     - the VM-only literal wordings: every `snprintf(<msg>, …, "<literal>"`
#       fault text the VM spells itself (value-baking forms, checker-less and
#       internal wordings, §2.2) — they are not drift, but they are not in the
#       table either, so they are counted here where a reader can see them;
#     - (-v) every allow-listed textless native latch, with its reason.
#
# Usage: tools/faultmsg_census.sh [-v] [<repo-root>]
#   -v  print every listed site (file:line), not only the counts.
#
# Exit: 0 clean, 1 a FAIL rule above fired, 2 usage / missing input,
#       77 no python3 (ctest SKIP).
set -eu

verbose=0
if [ "${1:-}" = "-v" ]; then
    verbose=1
    shift
fi
root=${1:-$(cd "$(dirname "$0")/.." && pwd)}
table=$root/include/velo/lang/faultmsg.h
[ -f "$table" ] || {
    echo "faultmsg_census: no $table" >&2
    exit 2
}
command -v python3 >/dev/null 2>&1 || {
    echo "faultmsg_census: needs python3 -- skipped" >&2
    exit 77
}

# ONE_SIDED: rows that only one backend reads ON PURPOSE. Format:
# `<ROW> <vm|native|shared> <reason>`. `shared`: raised inside a runtime
# library both backends call (src/velo/lang/shared_coll.c, served.c), each
# forwarding the kind it returns.
ONE_SIDED='
VELO_LANG_FAULT_TXN_NEGATIVE_INDEX shared raised by shared_coll.c, which both backends call; each forwards the kind
VELO_LANG_FAULT_SERVED_STOPPED shared raised by served.c (a stopped owner fails the request), which both backends call; each forwards the kind its take returns
VELO_LANG_FAULT_PIPE_FULL_NO_PARK vm native declines every context that cannot park at a pipe
VELO_LANG_FAULT_PIPE_CLOSED_NO_PARK vm native declines every context that cannot park at a pipe
'

# TEXTLESS_OK: native latches that carry no message ON PURPOSE (rule 4,
# gitea #575 triage). `<file> <function> <count> <reason>`.
TEXTLESS_OK='
include/velo/lang/cgrt.h velo_cgrt_fault 1 the latch helper itself; its caller latches the text
include/velo/lang/cgrt.h velo_cgfault 1 the latch helper itself; its caller latches the text
include/velo/lang/cgrt.h velo_cgfault_code 1 the code-latch helper itself; its caller latches the text
include/velo/lang/cgrt.h velo_cgexit 1 not a fault line: exit() latches the silent VELO_ERROR_LANG_EXIT, which reports nothing
include/velo/lang/cgobj.h velo_cgstr_to_i64 1 unreachable: only a checker-PROVEN literal int(s) lowers here
include/velo/lang/cgobj.h velo_cgstr_to_f64 1 unreachable: only a checker-PROVEN literal float(s) lowers here
include/velo/lang/cgsock.h velo_cg_sock_read_raw 2 defensive: the emitted park validated max and polled the fd first
src/velo/lang/codegen_async_spawn.c lower_native_proto_dispatch_spawn 1 unreachable default arm: the checker proves a concrete type
src/velo/lang/codegen_async_spawn.c lower_native_fnval_dispatch_spawn 1 unreachable default arm: every spawn entry of the unit has an arm; a NULL record comes from a faulted callee read, which latched its own text
src/velo/lang/codegen_struct_closure.c push_spawn_entry_stub 1 unreachable: a record with a spawn entry is always called through the dispatch, never its fn
src/velo/lang/codegen_struct.c emit_native_dispatch_helpers 1 unreachable default arm: the checker proves a concrete type
src/velo/lang/codegen_struct_closure.c emit_fn_typedefs 1 defensive: a NULL record arrives only from a faulted callee read, which latched its own text; a NULL with nothing latched is unreachable and kept loud, never a silent zero (#567 S5 review)
src/velo/lang/codegen_render_desc.c rd_emit_print_def 1 a print line sink OOM: the VM print opcode latches VELO_ERROR_OUT_OF_MEMORY with no message too
src/velo/lang/codegen_render_desc.c rd_emit_main_error_def 1 not a fault: it CLEARS the latch (= VELO_SUCCESS) a faulting __str__ set while rendering the main error line (gitea #547 S4)
src/velo/lang/codegen_export_convert.c emit_export_in_str 1 @export host boundary: the code is the host answer, no fault line is printed
src/velo/lang/codegen_export_convert.c emit_export_in_converter 1 @export host boundary: the code is the host answer, no fault line is printed
src/velo/lang/codegen_export_convert.c emit_export_out_converter 1 @export host boundary: the code is the host answer, no fault line is printed
src/velo/lang/codegen_export_convert.c emit_export_in_list_converter 2 @export host boundary: the code is the host answer, no fault line is printed
src/velo/lang/codegen_export_convert.c emit_export_out_list_converter 2 @export host boundary: the code is the host answer, no fault line is printed
src/velo/lang/codegen_export_convert.c emit_export_in_sum_converter 1 @export host boundary: the code is the host answer, no fault line is printed
src/velo/lang/codegen_export_convert.c emit_export_out_sum_converter 1 @export host boundary: the code is the host answer, no fault line is printed
src/velo/lang/codegen_extern.c emit_extern_nrt_wrappers 2 the @extern argument block allocation: OOM before the call, reachable only under a cap (the OOM class is #45)
src/velo/lang/codegen_extern.c emit_extern_cpx_wrappers 3 the @extern job/argument allocation: OOM before the call, reachable only under a cap (the OOM class is #45)
include/velo/lang/cgrt.h velo_cgfault_drop 1 not a fault: it CLEARS the latch a defer set while a fault unwinds (DEC-99-2)
src/velo/lang/codegen_stmt_exit.c lower_fault_defers 1 not a fault: the fault edge clears and restores the latch around each defer body (DEC-99-2)
src/velo/lang/codegen_stmt_exit.c lower_one_defer 1 not a fault: a defer nested in a defer body clears the latch around its body when a fault is latched, then restores it
src/velo/lang/codegen_async_domain.c emit_fchain_entry 1 not a fault: the fault chain clears the latch it saved in velo__fsave (DEC-99-2)
src/velo/lang/codegen_async_domain.c emit_cancel_chain 1 not a fault: the end of the fault chain restores the saved original fault (DEC-99-2)
'

VERBOSE=$verbose ONE_SIDED=$ONE_SIDED TEXTLESS_OK=$TEXTLESS_OK exec python3 -I - "$root" <<'PY'
import glob, os, re, sys

root = sys.argv[1]
verbose = os.environ.get("VERBOSE") == "1"
one_sided = {}
for line in os.environ.get("ONE_SIDED", "").splitlines():
    parts = line.split(None, 2)
    if len(parts) >= 2:
        one_sided[parts[0]] = parts[1]

lang = os.path.join(root, "src/velo/lang")
inc = os.path.join(root, "include/velo/lang")
table = os.path.join(inc, "faultmsg.h")

# The VM side: the dispatch loop, its fragments, the natives table.
vm_files = sorted(
    [
        os.path.join(lang, "vm.c"),
        os.path.join(lang, "native.c"),
        os.path.join(lang, "native_io.c"),
        os.path.join(lang, "native_list.c"),
        os.path.join(lang, "native_debug.c"),
        os.path.join(lang, "extern_ffi.c"),
    ]
    + glob.glob(os.path.join(lang, "vm_*.inc"))
    + glob.glob(os.path.join(lang, "vm_*.c"))
)
# The native side: the runtime headers generated C includes, the emitters,
# the run host.
nat_files = sorted(
    glob.glob(os.path.join(inc, "cg*.h"))
    + glob.glob(os.path.join(lang, "codegen*.c"))
    + glob.glob(os.path.join(lang, "cg_*.c"))
)


def read(p):
    with open(p, encoding="utf-8") as f:
        return f.read()


# One tokenising pass: string and char literals are matched FIRST, so a `/*`
# or `//` inside an emitted-C string is kept, not taken for a comment.
TOKEN = re.compile(
    r'"(?:[^"\\\n]|\\.)*"' r"|'(?:[^'\\\n]|\\.)*'" r"|/\*.*?\*/|//[^\n]*",
    re.S,
)


def strip_comments(src):
    # Keep line numbers: replace each comment by its newlines.
    def keep(m):
        t = m.group(0)
        if t.startswith("/"):
            return "\n" * t.count("\n")
        return t

    return TOKEN.sub(keep, src)


def logical_literals(src):
    """Yield (line, text) per run of ADJACENT string literals (C joins
    `"a " "b"` into one), so a wording split across lines is still seen."""
    run, start, end = [], 0, -1
    for m in TOKEN.finditer(src):
        if not m.group(0).startswith('"'):
            continue  # a char literal (`'"'`) or a comment, not a string
        body = m.group(0)[1:-1]
        if run and src[end:m.start()].strip() == "":
            run.append(body)
        else:
            if run:
                yield src.count("\n", 0, start) + 1, "".join(run)
            run, start = [body], m.start()
        end = m.end()
    if run:
        yield src.count("\n", 0, start) + 1, "".join(run)


tsrc = strip_comments(read(table))
enum_m = re.search(r"typedef enum velo_lang_fault_kind \{(.*?)\}", tsrc, re.S)
if not enum_m:
    print("faultmsg_census: cannot find velo_lang_fault_kind_t", file=sys.stderr)
    sys.exit(2)
rows = re.findall(r"\b(VELO_LANG_FAULT_[A-Z0-9_]+)\b", enum_m.group(1))

# Each row's fixed text: the adjacent string literals after `case ROW:
# return`. A row whose text pastes a macro (GEN_DEPTH) has no plain literal
# to compare and is skipped by rule 2 (its length is still bounded by rule 3
# only when it is plain).
texts = {}
for m in re.finditer(
    r"case (VELO_LANG_FAULT_[A-Z0-9_]+):\s*return\s+((?:\"(?:[^\"\\]|\\.)*\"\s*)+);",
    tsrc,
):
    lits = re.findall(r"\"((?:[^\"\\]|\\.)*)\"", m.group(2))
    texts[m.group(1)] = "".join(lits)

fails = []

# The runtime libraries both backends call (a `shared` row): the shared
# collections and the served Dict.
shared_files = [os.path.join(lang, "shared_coll.c"),
                os.path.join(lang, "served.c")]


srcs = {p: strip_comments(read(p)) for p in vm_files + nat_files + shared_files}


def reads(files, row):
    pat = re.compile(r"\b" + row + r"\b")
    return any(pat.search(srcs[p]) for p in files)


# Rule 1: every fixed row and every value-baking `_FMT` row on both sides.
fmt_rows = sorted(set(re.findall(r"#define (VELO_LANG_FAULT_\w+_FMT)\b", tsrc)))
for row in rows + fmt_rows:
    v, n = reads(vm_files, row), reads(nat_files, row)
    if v and n:
        continue
    side = one_sided.get(row)
    if side == "vm" and v and not n or side == "native" and n and not v:
        continue
    if side == "shared" and reads(shared_files, row):
        continue
    where = "neither backend" if not (v or n) else ("only the VM" if v else "only native")
    fails.append(f"{row}: read by {where}")

# Rule 2: no second copy of a row's text as a (logical) literal.
by_text = {}
for row, text in texts.items():
    by_text.setdefault(text, row)
for p, s in srcs.items():
    lines = s.splitlines()
    for i, lit in logical_literals(s):
        row = by_text.get(lit)
        # An emitter's own compile-time failure (cg_fail) is a diagnostic
        # about the EMITTER, not a runtime fault wording.
        if row is None or "cg_fail(" in lines[i - 1]:
            continue
        rel = os.path.relpath(p, root)
        fails.append(f"{row}: its wording is spelled again at {rel}:{i}")

# Rule 3: every fixed text fits the message buffers, whose ONE capacity is
# value.h's VELO_LANG_EVAL_ERROR_MAX (cgrt.h's VELO_CG_FAULT_MSG_MAX is
# defined as it, gitea #606). (The unicode_escape decode over-counts a
# non-ASCII wording -- the safe direction; none is non-ASCII today.)
with open(os.path.join(inc, "value.h"), encoding="utf-8") as f:
    cap_m = re.search(r"#define VELO_LANG_EVAL_ERROR_MAX (\d+)", f.read())
if cap_m is None:
    print("faultmsg_census: VELO_LANG_EVAL_ERROR_MAX not found in value.h",
          file=sys.stderr)
    sys.exit(2)
room = int(cap_m.group(1)) - 1  # the NUL
for row, text in texts.items():
    n = len(bytes(text, "utf-8").decode("unicode_escape").encode("utf-8"))
    if n > room:
        fails.append(f"{row}: {n} bytes, over the {room} a fault message holds")

# Rule 5 (gitea #612): a RUNTIME-formatted native message must fit the
# carried text of a failed future (VELO_LANG_FAULT_CARRY_TEXT_MAX), or an
# async callee called sync would cut it where the VM, which makes no future,
# prints it whole. A `_FMT` row is runtime-formatted when it is the format
# argument of a `velo_cgmsgf(` / `_FAULT_NAMED(` call in a runtime header
# (the emitter-baked rows are literals, carried as a pointer, never cut).
# Worst case: %lld 20 bytes, %d 11, %s / %.*s NAME_WORST bytes (a builtin's
# name -- the runtime-formatted rows take only literal builtin names).
NAME_WORST = 24
with open(table, encoding="utf-8") as f:
    carry_m = re.search(r"#define VELO_LANG_FAULT_CARRY_TEXT_MAX (\d+)", f.read())
if carry_m is None:
    print("faultmsg_census: VELO_LANG_FAULT_CARRY_TEXT_MAX not found",
          file=sys.stderr)
    sys.exit(2)
carry_room = int(carry_m.group(1)) - 1  # the NUL
fmt_text = {}
for m in re.finditer(
    r"#define (VELO_LANG_FAULT_\w+_FMT)((?:\s*\\?\s*\"(?:[^\"\\]|\\.)*\")+)",
    tsrc,
):
    lits = re.findall(r"\"((?:[^\"\\]|\\.)*)\"", m.group(2))
    fmt_text[m.group(1)] = "".join(lits)
runtime_fmt = set()
for p in nat_files:
    if not p.startswith(inc):
        continue  # the emitters bake their rows into literals at emit time
    runtime_fmt.update(
        re.findall(
            r"(?:velo_cgmsgf\(|_FAULT_NAMED\([^,]+,)\s*(VELO_LANG_FAULT_\w+_FMT)\b",
            srcs[p],
        )
    )
for row in sorted(runtime_fmt):
    t = bytes(fmt_text[row], "utf-8").decode("unicode_escape")
    if re.search(r"%(?!lld|d|s|\.\*s|%)", t):
        fails.append(
            f"{row}: a conversion rule 5 cannot size (only %lld, %d, %s and "
            "%.*s) -- teach the census its width"
        )
        continue
    worst = len(
        re.sub(
            r"%\.\*s|%s|%lld|%d",
            "",
            t,
        )
    )
    worst += NAME_WORST * len(re.findall(r"%\.\*s|%s", t))
    worst += 20 * t.count("%lld") + 11 * t.count("%d")
    if worst > carry_room:
        fails.append(
            f"{row}: worst case {worst} bytes formatted at runtime, over the "
            f"{carry_room} a failed future carries -- shorten the wording "
            "(an async callee called sync would cut it, the VM would not)"
        )

# Lists.
vm_lit = re.compile(
    r"snprintf\(\s*[\w>.-]*msg\s*,[^,]*,\s*\"((?:[^\"\\]|\\.)*)\""
)
vm_only = []
for p in vm_files:
    s = srcs[p]
    for m in vm_lit.finditer(s):
        if m.group(1) == "%s":
            continue  # a copy of a message already made elsewhere
        line = s.count("\n", 0, m.start()) + 1
        vm_only.append((os.path.relpath(p, root), line, m.group(1)))

# Rule 4: textless native latches. A `velo_error_code_t *velo__err = `
# DECLARATION is not a latch.
latch = re.compile(
    r"velo_cgfault\(|velo_cgrt_fault\(|velo_cgerr_latch\("
    r"|(?<!velo_error_code_t )\*\(?velo__err\)? = "
)
texted = re.compile(
    r"velo_cgmsg|velo_cgfault_kind|velo_cgfault_code_msg|velo_cgfault_adopt"
    r"|fault_text|_FMT\b|_msg\(|_FAULT_NAMED"
)
textless_ok = {}
for line in os.environ.get("TEXTLESS_OK", "").splitlines():
    parts = line.split(None, 3)
    if len(parts) == 4:
        textless_ok[(parts[0], parts[1])] = (int(parts[2]), parts[3])
textless = {}
for p in nat_files:
    lines = srcs[p].splitlines()
    rel = os.path.relpath(p, root)
    fn = "?"
    for i, line in enumerate(lines):
        m = re.match(r"([a-z_][a-z0-9_]*)\(", line)
        if m:
            fn = m.group(1)  # the enclosing function's definition line
        # Column-0 `velo_cg…(` is the latch helper's own DEFINITION.
        if not latch.search(line) or re.match(r"velo_cg", line):
            continue
        if texted.search("\n".join(lines[max(0, i - 3) : i + 13])):
            continue
        textless.setdefault((rel, fn), []).append(i + 1)
for key, sites in sorted(textless.items()):
    allowed = textless_ok.get(key, (0, ""))[0]
    if len(sites) != allowed:
        where = ", ".join(f"{key[0]}:{n}" for n in sites)
        fails.append(
            f"textless native latch in {key[1]} ({len(sites)} site(s), "
            f"{allowed} allowed): {where} -- latch the VM's wording "
            "(a faultmsg.h row), or add a TEXTLESS_OK entry with the reason"
        )
for key in sorted(textless_ok):
    if key not in textless:
        fails.append(
            f"stale TEXTLESS_OK entry {key[0]} {key[1]}: no textless latch "
            "left there -- drop the entry"
        )

print(f"faultmsg_census: {len(rows)} rows, {len(texts)} plain fixed wordings")
print(f"  VM-only literal wordings (not in the table): {len(vm_only)}")
if verbose:
    for f, l, t in vm_only:
        print(f"    {f}:{l}: \"{t}\"")
nok = sum(len(v) for v in textless.values())
print(f"  TEXTLESS native latches (allow-listed, rule 4): {nok}")
if verbose:
    for key, sites in sorted(textless.items()):
        reason = textless_ok.get(key, (0, "NOT ALLOW-LISTED"))[1]
        for n in sites:
            print(f"    {key[0]}:{n} [{key[1]}] {reason}")
if fails:
    for f in fails:
        print(f"FAIL: {f}")
    print(f"faultmsg_census: {len(fails)} failure(s)")
    sys.exit(1)
print("faultmsg_census: OK (every row read by both backends, no second copy)")
PY
