<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# 0.1.0 benchmarks, pinned re-run

A pinned re-run made on 2026-11-15, for the 0.1.3 release (gitea #189): the
0.1.0 tag's own Release `-DVELO_BUILD_BENCH=ON` build, run by
`tools/bench_report.sh --cpus 2,4` from 6b64d8a03 (the tag's own script has
no `--cpus`), on the 16-core desktop (AMD Ryzen 9 9950X), idle (1-minute
load under 0.6 at the start). `report.md`'s Git hash row names the tree the
SCRIPT ran from, not the measured build ("DIRTY" there is this release's
uncommitted report data); its Velo version row is the build's.
The original, unpinned report beside this directory is unchanged. Why pin:
`docs/reports/README.md`; the table across releases:
`docs/reports/0.1.3/pinned-history.md`.
