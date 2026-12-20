<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo 0.1.5 cores sweep (`tools/cores_sweep.sh`)

| Field | Value |
|---|---|
| Timestamp (local) | 2026-12-19 00:04 +0200 (the run below); 2026-12-18 22:07 +0200 (run 1) |
| Velo version | 0.1.5 |
| Binary | build-rel (Release, `-DVELO_BUILD_BENCH=ON`) at 3f46a6901 |
| CPU | AMD Ryzen 9 9950X (16 cores / 32 threads) |
| Load average at start | 0.41 3.91 4.99 (after the Linux nightly ended at 00:02, no lanes, no builds); run 1: 0.37 1.89 2.17 |
| Command | `tools/cores_sweep.sh --velo build-rel/src/velo autopar pfor domain` |
| Affinity | none: a multi-core sweep is not pinned |

Every run is checked (checksums); timings are never gated. `autopar` is the
automatic parallel comprehension (docs/auto-parallel-design.md: no keyword,
the checker proves the comprehension touches nothing); `pfor` is the same
work written as a `parallel for`.

```
== automatic parallel comprehension: 2000 elements x 3000-step LCG (VM and native)
  cores 1      0.1469 s  speedup  1.00x   native    0.0178 s  speedup  1.00x
  cores 2      0.0752 s  speedup  1.95x   native    0.0112 s  speedup  1.59x
  cores 4      0.0416 s  speedup  3.53x   native    0.0071 s  speedup  2.51x
  cores 8      0.0247 s  speedup  5.95x   native    0.0046 s  speedup  3.87x
  cores 16     0.0174 s  speedup  8.44x   native    0.0039 s  speedup  4.56x
== parallel for: 2000 slots x 3000-step LCG (VM and native)
  cores 1      0.1404 s  speedup  1.00x   native    0.0176 s  speedup  1.00x
  cores 2      0.0765 s  speedup  1.84x   native    0.0113 s  speedup  1.56x
  cores 4      0.0440 s  speedup  3.19x   native    0.0075 s  speedup  2.35x
  cores 8      0.0317 s  speedup  4.43x   native    0.0051 s  speedup  3.45x
  cores 16     0.0210 s  speedup  6.69x   native    0.0039 s  speedup  4.51x
== Domain fan-out: 500 children x 3000-step LCG (VM and native; senders placed since #447 S3)
  cores 1      0.0429 s  speedup  1.00x   native    0.0065 s  speedup  1.00x
  cores 2      0.0262 s  speedup  1.64x   native    0.0044 s  speedup  1.48x
  cores 4      0.0165 s  speedup  2.60x   native    0.0036 s  speedup  1.81x
  cores 8      0.0117 s  speedup  3.67x   native    0.0038 s  speedup  1.71x
  cores 16     0.0115 s  speedup  3.73x   native    0.0033 s  speedup  1.97x
```

## Run 1 (same binary, 2026-12-18 22:07)

```
== automatic parallel comprehension: 2000 elements x 3000-step LCG (VM and native)
  cores 1      0.1415 s  speedup  1.00x   native    0.0196 s  speedup  1.00x
  cores 2      0.0760 s  speedup  1.86x   native    0.0106 s  speedup  1.85x
  cores 4      0.0419 s  speedup  3.38x   native    0.0076 s  speedup  2.58x
  cores 8      0.0250 s  speedup  5.66x   native    0.0046 s  speedup  4.26x
  cores 16     0.0202 s  speedup  7.00x   native    0.0040 s  speedup  4.90x
== parallel for: 2000 slots x 3000-step LCG (VM and native)
  cores 1      0.1389 s  speedup  1.00x   native    0.0174 s  speedup  1.00x
  cores 2      0.0762 s  speedup  1.82x   native    0.0106 s  speedup  1.64x
  cores 4      0.0466 s  speedup  2.98x   native    0.0063 s  speedup  2.76x
  cores 8      0.0248 s  speedup  5.60x   native    0.0047 s  speedup  3.70x
  cores 16     0.0209 s  speedup  6.65x   native    0.0038 s  speedup  4.58x
== Domain fan-out: 500 children x 3000-step LCG (VM and native; senders placed since #447 S3)
  cores 1      0.0417 s  speedup  1.00x   native    0.0068 s  speedup  1.00x
  cores 2      0.0257 s  speedup  1.62x   native    0.0049 s  speedup  1.39x
  cores 4      0.0165 s  speedup  2.53x   native    0.0039 s  speedup  1.74x
  cores 8      0.0120 s  speedup  3.48x   native    0.0036 s  speedup  1.89x
  cores 16     0.0134 s  speedup  3.11x   native    0.0035 s  speedup  1.94x
```

## Reading it

- One run per row each time. The 16-core times are 4-20 ms end to end, so
  start-up is a large share and a speedup moves with a millisecond: between
  the two runs the 16-core VM speedup reads 7.00x / 8.44x (autopar) and
  3.11x / 3.73x (Domain), about 20% apart; `pfor` VM (6.65x / 6.69x) and
  every native 16-core figure (4.56-4.90x, 4.51-4.58x, 1.94-1.97x) agree
  within 8%. Compare seconds, not ratios.
- **The automatic parallel comprehension scales like the `parallel for` it
  replaces:** at 1 core the two cost the same (VM 0.147 / 0.140 s, native
  0.018 s), and at 16 cores autopar reads 0.017-0.020 s against `pfor`'s
  0.021 s on the VM.
- Against 0.1.3 (`docs/reports/0.1.3/cores-sweep.md`; 0.1.4 has no sweep):
  `parallel for` VM 0.1473 -> 0.1404 s at 1 core and 0.0240 -> 0.0210 s at
  16 (6.14x -> 6.69x); Domain fan-out at 16 cores 0.0104 -> 0.0115 s VM
  (3.82x -> 3.73x) and 0.0031 -> 0.0033 s native (2.13x -> 1.97x), a
  single run of 3-12 ms programs.
