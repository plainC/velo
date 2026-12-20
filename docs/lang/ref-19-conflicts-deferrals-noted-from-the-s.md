<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
## Conflicts / deferrals noted from the source docs

- `docs/domain.velo:173` `while Domain()` is a typo for `with Domain()`.
- Meta-language (on-the-fly token/grammar mutation) — **deferred** to P6; fixed
  base grammar first.
- Strict whitespace rules from `../items/velo.md` (single-space between tokens,
  trailing-ws is an error, `  #` two-space comment) — Phase 1 implements
  indentation (multiple-of-4), NEWLINE, and `#`-to-end-of-line comments; the
  stricter single-space / two-space-comment / trailing-ws-error rules are a
  documented Phase-1.x refinement.
- `time.sleep(50ms) → io_uring` — lowers to the existing `velo_task_sleep_ms`; no
  io_uring backend yet.
- Two backends (C / bytecode) — neither built in P1; the AST targets task
  lowering first.

---

See also: `docs/lang/decline-census.md` — the expression-decline census
(what boxes to the VM and why, probed per-HEAD; includes the
decline-self-naming follow-ups) — and `docs/lang/dunder-census.md` — the
dunder-gap census (the live dispatch set, the probed gaps, and the
ranked add/never-add proposal).
