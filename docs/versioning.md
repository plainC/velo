<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Versioning policy

Velo versions are `MAJOR.MINOR.PATCH`, and the **minor** number carries the
promise: an **even** minor is a **stable** line, an **odd** minor is a
**development** line.

| Line | Kind | What it is |
|------|------|------------|
| 0.1.x | development (odd) | The public preview. Breaking changes are expected and called out in [NEWS.md](../NEWS.md). |
| 0.2.x | stable (even) | 0.2.0 hardens the preview: fixes, polish and documentation, with no breaking change to the language or the documented standard library (soundness and security fixes excepted). 0.2.1 and later extend the standard library, additively only. |
| 0.3.x | development (odd) | The next development cycle: new language design. |

## What a stable line promises

On a stable line (0.2.x), nothing covered here breaks (soundness and security
fixes excepted, see below). Two things are covered:

- **The language core**: syntax and semantics under the naming freeze
  ([lang/naming.md](lang/naming.md)). A program that compiles on 0.2.0
  compiles and behaves the same on every later 0.2.x, bar that exemption.
- **The documented standard library API**: 0.2.1 and later only add to it.

Not promised:

- the command-line flags of `velo` and the format of its query output
  (`--outline`, `--slice`, `--facts` and the like);
- the C runtime ABI and the C signatures of `@export`ed tasks, not before 1.0.

A development line (0.1.x, 0.3.x) makes no such promise: breaking changes are
expected, and each is listed under "Breaking changes" in NEWS.

## The exemption: soundness and security fixes

A soundness fix (a VM/native divergence, a memory-safety bug) or a security fix
is exempt from a stable line's promise: it may change what a program does, even
on 0.2.x. Where the two backends disagreed, the fixed behaviour is the one the
language documentation ([lang/README.md](lang/README.md)) specifies. NEWS lists
such a change under "Breaking changes", with a note that it is a soundness or
security fix.

## How a removal is announced

- On a stable line, something that has to go first gets a **deprecation
  warning**: a diagnostic note that points at its replacement. It is removed
  only in the next odd line (0.3.0 after 0.2.x), never within the stable one.
- NEWS carries a **Deprecated** section for a stable line's releases, and a
  **Breaking changes** section for a development line's releases, and for a
  stable line's soundness or security fixes.

## Maintenance

Once 0.3 starts, 0.2.x receives only soundness fixes (a VM/native divergence,
a memory-safety bug) and security fixes.
