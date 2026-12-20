# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""The csv benchmark's Python contenders (bench/csv/README.md): read one
file and print one CSVBENCH row in bench_csv.velo's shape, so the runner can
hold every contender's counts to the others'.

    python3 -I py_contender.py <path> <contender>

rows contenders (every record, the header included; sum = the cells' total
length): reader. typed contenders (the data rows as id/name/qty/price/flag;
sum = the total qty plus the names' total length): typed (csv.reader with
int()/float()), dictreader (csv.DictReader, the same conversions), pandas
(read_csv with dtypes). Exit 3 when pandas is not installed, 1 on a
usage error.
"""

import csv
import resource
import sys
import time


def peak_kb():
    r = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
    return r // 1024 if sys.platform == "darwin" else r


def run_reader(path):
    rows = fields = total = 0
    with open(path, newline="", encoding="utf-8") as f:
        for row in csv.reader(f):
            rows += 1
            fields += len(row)
            for cell in row:
                total += len(cell)
    return rows, fields, total


def run_typed(path):
    rows = total = 0
    with open(path, newline="", encoding="utf-8") as f:
        it = csv.reader(f)
        next(it)
        for rec in it:
            int(rec[0])
            qty = int(rec[2])
            float(rec[3])
            rows += 1
            total += qty + len(rec[1])
    return rows, rows * 5, total


def run_dictreader(path):
    rows = total = 0
    with open(path, newline="", encoding="utf-8") as f:
        for rec in csv.DictReader(f):
            int(rec["id"])
            qty = int(rec["qty"])
            float(rec["price"])
            rows += 1
            total += qty + len(rec["name"])
    return rows, rows * 5, total


def run_pandas(path):
    import pandas
    df = pandas.read_csv(path, dtype={"id": "int64", "name": "str",
                                      "qty": "int64", "price": "float64",
                                      "flag": "str"},
                         keep_default_na=False)
    rows = len(df)
    total = int(df["qty"].sum()) + int(df["name"].str.len().sum())
    return rows, rows * 5, total


RUNS = {"reader": run_reader, "typed": run_typed,
        "dictreader": run_dictreader, "pandas": run_pandas}


def main(argv):
    if len(argv) != 3 or argv[2] not in RUNS:
        sys.stderr.write(__doc__)
        return 1
    if argv[2] == "pandas":
        # Imported before the clock starts: the time is the read's alone.
        try:
            import pandas  # noqa: F401
        except ImportError:
            print("bench_csv: pandas is not installed")
            return 3
    t0 = time.monotonic_ns()
    got = RUNS[argv[2]](argv[1])
    ms = (time.monotonic_ns() - t0) // 1000000
    print(f"CSVBENCH rows={got[0]} fields={got[1]} sum={got[2]} "
          f"ms={ms} peak_kb={peak_kb()}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
