<!-- SPDX-License-Identifier: GPL-2.0-only -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The csv benchmark (docs/csv-design.md section 7, slice C5a)

How fast velo's `csv` reader reads, natively and on the VM, next to
Python's `csv` module and pandas. It is the baseline the C record scanner
(C5b) and SIMD (C7) are measured against.

## Run it

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel
sh bench/csv/run.sh                       # the report profile, build-rel
sh bench/csv/run.sh --profile full        # bigger files, 3 trials
```

`tools/bench_report.sh` runs it too (the build's `bench/bench_csv`
launcher). Numbers mean something only on an idle box
(`tools/idle_bench.sh`); the ctest case `bench_csv_runs` runs the `gate`
profile and judges the exit status only, never a time.

## The files

`gen.py` writes each one, seeded, with a header row, CRLF line ends and
ASCII text only:

| Shape | Columns | What it stresses |
|---|---|---|
| narrow | `id,name,qty,price,flag` | the per-record and per-field cost |
| quoted | the same, a third of the names quoted, holding `""`, `,` and a line break | the quoted path |
| wide | 100 int columns | the per-field cost of a long record |

The report profile reads 64 MiB files; the VM reads 8 MiB twins
(section 7.1: about 10 MB/s), which Python reads as well.

## The contenders

| Contender | Mode | What it does |
|---|---|---|
| `velo-native`, `velo-vm` | rows | `csv.file_reader` and a `next` loop (`bench_csv.velo`) |
| `velo-native`, `velo-vm` | typed | the same, each row decoded by `@derive[csv]`'s `from_csv` |
| `py-reader` | rows | `csv.reader` |
| `py-typed` | typed | `csv.reader` with `int()` / `float()` per cell |
| `py-dictreader` | typed | `csv.DictReader`, the same conversions |
| `py-pandas` | typed | `pandas.read_csv` with dtypes (a SKIP row without pandas) |

A wide file is read in rows mode only. Every run prints its counts (rows,
fields and the cell-length sum in rows mode; rows and the `qty` plus name
length sum in typed mode); the runner fails when two contenders read
different counts from one file, so a fast wrong reader cannot pass.

## The report

`<out>/report.md`: one table row per run, with the read's wall time (the
process start excluded), MB/s, rows/s and the peak resident size.
`<out>/rows.txt` holds the raw rows and `<out>/raw/` every run's output.
Go's and Rust's readers are not contenders yet (no toolchain on the
benchmark boxes; section 7.1).
