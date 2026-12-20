# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""csv_oracle: Python's csv module as the oracle for velo's csv module.

    python3 -I csv_oracle.py gen <dir> <seeds>
    python3 -I csv_oracle.py compare <dir> <velo-output> <known.tsv>

Run by tools/csv_oracle.sh (docs/csv-design.md section 10, C1b).

`gen` writes, per reader dialect and seed, a seeded nasty CSV file (quotes,
CRLF and a lone CR in and out of quotes, doubled quotes, escapes, blank
lines, a final line without its terminator, a BOM on some), and per writer
dialect and seed a file of rows (fields joined by US, each row led by STX
and ended by RS; on Python 3.12.3 and later only, whose writer's rules
velo's follows); `<dir>/manifest.tsv` names each case (kind, name,
dialect, file), and `<dir>/expect.txt` holds Python's answer for each in
the census's line format (tools/csv_oracle.velo says it). A writer case
Python refuses is left out and counted.

`compare` reads velo's output and the expectations case by case. A case
whose velo lines are not rows ended by at most one error (a
`TEXT-DIFFERS` / `FEED-DIFFERS` line, an error before the last line) is a
mismatch. A reader case agrees when the lines are equal, or when both
sides end in an error and their rows before it are equal (Python's error
has no position to compare). It is a KNOWN departure when one side stops
at an error where the other reads on, the rows before the stop are equal,
and a row of `known.tsv` names it: `dialect TAB side TAB message TAB
regex TAB extra TAB reason`, where `side` (velo or python) is the side
that stops; `extra` is `1` when the other side must read exactly one
more record (the one refused) or `any`; the regex (on the input's bytes)
must match AT velo's error position for a velo row (a lookbehind sees
the bytes before it), anywhere in the input for a python row. Everything
else is a mismatch: the first few are printed with the input, and the
exit status is 1. A known row that judged no case is reported with a
warning."""

import csv
import io
import os
import random
import re
import sys

SHOW = int(os.environ.get("VELO_CSV_ORACLE_SHOW", "8"))
US = "\x1f"
RS = "\x1e"

# name: (Python's reader keywords, the characters the generator mixes in)
READ_DIALECTS = {
    "excel": ({}, ",", '"', ""),
    "skip": ({"skipinitialspace": True}, ",", '"', ""),
    "esc": ({"escapechar": "\\"}, ",", '"', "\\"),
    "escnodq": ({"escapechar": "\\", "doublequote": False}, ",", '"', "\\"),
    "lenient": ({"strict": False}, ",", '"', ""),
    "tsv": ({"delimiter": "\t", "quoting": csv.QUOTE_NONE,
             "escapechar": "\\"}, "\t", "", "\\"),
    "pipe": ({"delimiter": "|", "quotechar": "'"}, "|", "'", ""),
}

WRITE_DIALECTS = {
    "excel": {},
    "esc": {"escapechar": "\\"},
    "escnodq": {"escapechar": "\\", "doublequote": False},
    "none": {"escapechar": "\\", "quoting": csv.QUOTE_NONE},
    "bang": {"lineterminator": "!"},
    "all": {"lineterminator": "\n", "quoting": csv.QUOTE_ALL},
    "space": {"delimiter": " "},
    "spaceskip": {"delimiter": " ", "skipinitialspace": True},
}


def esc(s):
    """A text on one line: backslash, CR and LF spelled as escapes."""
    return s.replace("\\", "\\\\").replace("\r", "\\r").replace("\n", "\\n")


def row_line(row):
    """One row as the census prints it: its field count, then the fields."""
    return "R%d:%s" % (len(row), esc(US.join(row)))


def gen_text(rnd, d, q, e):
    """A seeded nasty input for a dialect with delimiter d, quote q and
    escape e ("" for none)."""
    alpha = ["a", "b", d, "\n", "\r", " ", "  ", "\u00e9", "\r\n", d + d,
             d + " ", "\"", "'"]
    if q:
        alpha += [q, q + q, "x" + q + "y", q + d, d + q, " " + q]
    if e:
        alpha += [e, e + "a", e + d, e + "\n"]
        if q:
            alpha += [e + q]
    text = "".join(rnd.choice(alpha) for _ in range(rnd.randint(0, 60)))
    bom = rnd.randrange(8) == 0
    return text, bom


def py_read(text, kw):
    """Python's rows of `text`, and whether it stopped at an error. Strict
    unless the dialect says otherwise: velo's `Dialect.strict` defaults to
    True, Python's to False."""
    out = []
    kw = dict({"strict": True}, **kw)
    try:
        for row in csv.reader(io.StringIO(text, newline=""), **kw):
            out.append(row)
    except csv.Error as e:
        return out, str(e)
    return out, None


def gen(top, seeds):
    os.makedirs(os.path.join(top, "r"), exist_ok=True)
    os.makedirs(os.path.join(top, "w"), exist_ok=True)
    manifest = []
    expect = []
    refused = 0
    for name, (kw, d, q, e) in READ_DIALECTS.items():
        for seed in range(seeds):
            rnd = random.Random("%s-%d" % (name, seed))
            text, bom = gen_text(rnd, d, q, e)
            case = "r-%s-%d" % (name, seed)
            rel = "r/%s.csv" % case
            with open(os.path.join(top, rel), "w", encoding="utf-8",
                      newline="") as f:
                f.write(("\ufeff" if bom else "") + text)
            manifest.append("r\t%s\t%s\t%s" % (case, name, rel))
            rows, err = py_read(text, kw)
            expect.append("== " + case)
            expect.extend(row_line(r) for r in rows)
            if err is not None:
                expect.append("ERR " + err)
    alpha = ["a", ",", "\"", "\n", "\r", "\u00e9", "", "x\"y", "\\", "!",
             "b "]
    # Python's writer took its present quoting and escaping rules by 3.12.3
    # (3.9 differs in four of the dialects; 3.12.15 and 3.14 agree on every
    # case): an older one judges no writer. Its reader answers alike on 3.9.
    writers = WRITE_DIALECTS if sys.version_info >= (3, 12, 3) else {}
    for name, kw in writers.items():
        for seed in range(seeds):
            rnd = random.Random("w-%s-%d" % (name, seed))
            rows = [["".join(rnd.choice(alpha)
                             for _ in range(rnd.randint(0, 4)))
                     for _ in range(rnd.randint(2, 4))]
                    for _ in range(rnd.randint(1, 5))]
            buf = io.StringIO(newline="")
            try:
                csv.writer(buf, **kw).writerows(rows)
            except csv.Error:
                refused += 1
                continue
            case = "w-%s-%d" % (name, seed)
            rel = "w/%s.txt" % case
            with open(os.path.join(top, rel), "w", encoding="utf-8",
                      newline="") as f:
                f.write("".join("\x02" + US.join(r) + RS for r in rows))
            manifest.append("w\t%s\t%s\t%s" % (case, name, rel))
            expect.append("== " + case)
            expect.append("W" + esc(buf.getvalue()))
    with open(os.path.join(top, "manifest.tsv"), "w", encoding="utf-8",
              newline="\n") as f:
        f.write("\n".join(manifest) + "\n")
    with open(os.path.join(top, "expect.txt"), "w", encoding="utf-8",
              newline="\n") as f:
        f.write("\n".join(expect) + "\n")
    print("csv_oracle: %d cases (%d writer cases Python refuses left out)"
          % (len(manifest), refused))
    if not writers:
        print("csv_oracle: no writer cases: Python %d.%d.%d's writer "
              "predates 3.12.3's rules" % sys.version_info[:3])


def sections(path):
    """The case name -> its lines, in file order."""
    out = {}
    order = []
    cur = None
    with open(path, encoding="utf-8", errors="surrogateescape",
              newline="\n") as f:
        for line in f.read().split("\n"):
            if line.startswith("== "):
                cur = line[3:]
                order.append(cur)
                out[cur] = []
            elif cur is not None and line != "":
                out[cur].append(line)
    return out, order


def load_known(path):
    """The known departures, in the table's order: (dialect, side, message,
    regex, extra) -> how often each fired."""
    known = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            if line.startswith("#") or not line.strip():
                continue
            parts = line.rstrip("\n").split("\t")
            if (len(parts) != 6 or parts[1] not in ("velo", "python")
                    or parts[4] not in ("1", "any")):
                sys.exit("csv_oracle: %s: a row is dialect, velo|python, "
                         "message, regex, 1|any, reason: %r" % (path, line))
            known[tuple(parts[:5])] = 0
    return known


def split_case(lines):
    """A case's rows and its final error message (None without one), or
    None when the lines are not rows ended by at most one error: a
    `*-DIFFERS` line, or an error before the last line."""
    rows = lines
    err = None
    if lines and lines[-1].startswith("ERR"):
        rows, err = lines[:-1], lines[-1][4:]
    if any(not r.startswith("R") for r in rows):
        return None
    return rows, err


def err_offset(text, pos):
    """The byte offset in `text` of velo's `line:col` (a physical line ends
    at CRLF, LF or a lone CR; col counts bytes after a skipped BOM), or
    -1."""
    try:
        line, col = (int(x) for x in pos.split(":"))
    except ValueError:
        return -1
    data = text.encode("utf-8")
    start = 3 if data.startswith(b"\xef\xbb\xbf") else 0
    for m in re.finditer(rb"\r\n|\r|\n", data):
        if line <= 1:
            break
        start = m.end()
        line -= 1
    return start + col - 1 if line == 1 else -1


def judge(dialect, text, want, got, known):
    """`agree`, `known` (counted in `known`) or `mismatch`."""
    if want == got:
        return "agree"
    w = split_case(want)
    g = split_case(got)
    if w is None or g is None:
        return "mismatch"
    (w_rows, w_err), (g_rows, g_err) = w, g
    off = -1
    if g_err is not None:
        pos, _, g_err = g_err.partition(" ")
        off = err_offset(text, pos)
    if w_err is not None and g_err is not None and w_rows == g_rows:
        # Python's error has no position to compare.
        return "agree"
    if g_err is not None:
        # velo stopped first (Python read on, or stopped later).
        side, msg, short, long_ = "velo", g_err, g_rows, w_rows
    elif w_err is not None:
        side, msg, short, long_ = "python", w_err, w_rows, g_rows
    else:
        return "mismatch"
    if long_[:len(short)] != short:
        return "mismatch"
    data = text.encode("utf-8")
    for key in known:
        dia, kside, kmsg, rx, extra = key
        if dia != dialect or kside != side or kmsg != msg:
            continue
        if extra == "1" and len(long_) != len(short) + 1:
            continue
        if side == "velo":
            # The regex matches AT velo's error (a lookbehind sees before).
            hit = off >= 0 and re.compile(rx.encode()).match(data, off)
        else:
            hit = re.search(rx.encode(), data)
        if hit:
            known[key] += 1
            return "known"
    return "mismatch"


def compare(top, velo_out, known_path):
    want, order = sections(os.path.join(top, "expect.txt"))
    got, _ = sections(velo_out)
    known = load_known(known_path)
    dialect_of = {}
    file_of = {}
    with open(os.path.join(top, "manifest.tsv"), encoding="utf-8") as f:
        for line in f:
            kind, case, dialect, rel = line.rstrip("\n").split("\t")
            dialect_of[case] = dialect
            file_of[case] = rel
    tally = {"agree": 0, "known": 0, "mismatch": 0}
    missed = {}
    shown = 0
    for case in order:
        with open(os.path.join(top, file_of[case]), encoding="utf-8",
                  newline="") as f:
            text = f.read()
        if case not in got:
            verdict = "mismatch"
            g = ["(no output for this case)"]
        else:
            g = got[case]
            verdict = judge(dialect_of[case], text, want[case], g, known)
        tally[verdict] += 1
        if verdict == "mismatch":
            missed[dialect_of[case]] = missed.get(dialect_of[case], 0) + 1
        if verdict == "mismatch" and shown < SHOW:
            shown += 1
            print("MISMATCH %s (%s) input %r" % (case, dialect_of[case],
                                                text), file=sys.stderr)
            print("  python: %r" % want[case], file=sys.stderr)
            print("  velo:   %r" % g, file=sys.stderr)
    extra = sorted(set(got) - set(want))
    for case in extra[:4]:
        print("UNEXPECTED velo case %s" % case, file=sys.stderr)
    print("csv_oracle: %d cases: %d agree, %d known departures, %d mismatch"
          % (len(order), tally["agree"], tally["known"], tally["mismatch"]))
    if missed:
        print("csv_oracle: mismatches by dialect: %s" % ", ".join(
            "%s %d" % kv for kv in sorted(missed.items())))
    for (dialect, side, msg, _, _), n in known.items():
        print("csv_oracle:   known %s, %s stops at \"%s\": %d%s"
              % (dialect, side, msg, n,
                 "" if n else " (WARNING: this row judged no case)"))
    return 1 if tally["mismatch"] or extra else 0


def main(argv):
    if len(argv) == 4 and argv[1] == "gen":
        gen(argv[2], int(argv[3]))
        return 0
    if len(argv) == 5 and argv[1] == "compare":
        return compare(argv[2], argv[3], argv[4])
    print(__doc__.split("\n\n")[1], file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
