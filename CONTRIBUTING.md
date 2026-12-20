<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Contributing to Velo

Thanks for looking at Velo. This page says how to build it, how to run its
tests, where to report problems, and which engineering rules a change has to
respect. The longer reasoning behind each rule is in [docs/dev/](docs/dev/README.md).

## Build and run the tests

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build
```

[README.md](README.md) lists the requirements (a C11 compiler, CMake 3.21 or
newer, and the optional libraries some tests need), the Release and
thread-sanitizer builds, and the `-D` options. A test that needs a library or
tool that is not installed skips (ctest reports it as skipped); it does not
fail. Build in a directory outside the source tree or in `build/`, and cap the
parallelism of a build (`cmake --build build -j8`) on a small machine.

To run one test, `ctest --test-dir build -R <name>`. Lang cases are `.velo`
files under `tests/lang_cases/`; `velo --test <file>` runs the tests of one
program on the VM.

## Code style

C source is formatted with `clang-format` (the repository's `.clang-format`:
4 spaces, 80 columns, one statement per line). Run `clang-format -i <file>`
before you send a change. `clang-tidy` is configured in `.clang-tidy`; a
change should add no new finding in the files it touches. Every source file
carries an SPDX license header; `tools/check_spdx.areas` says which license
applies to which path.

## Issues

Open an issue on GitHub: <https://github.com/plainC/velo/issues>. Bug reports,
questions and ideas are all welcome there. A bug report is most useful with
the smallest program that shows it, the command you ran, what you expected and
what happened, and the output of `velo --version`.

An issue we act on is closed when the release that carries the change is
published, with a comment naming that release. In commit messages, NEWS and
documents a GitHub issue or pull request is written `github #N`
(`github #12`); `gitea #N`, or a bare `#N`, is the maintainers' private
tracker (see the last section).

## Pull requests

Which changes we take as pull requests depends on where they land:

- **Welcome:** the standard library (`src/velo/lang/stdlib/`) and modules,
  documentation, examples, tests, and bug fixes anywhere that come with a
  regression test.
- **Open an issue first:** new features in the language and its compiler
  (lexer, parser, type checker, both backends) and in the runtime and
  scheduler. A change there has to hold the engineering rules below (a
  language construct in every block context of both backends), so its design
  is agreed in the issue before any code; often the outcome is that the
  maintainers implement it.

A pull request should say what it changes and why, include a test that fails
without it when it changes behavior, and pass `ctest` on your machine. Small,
focused changes are easier to review than large ones.

**How a pull request lands.** The `master` branch on GitHub holds only
releases: each release is one commit, plus small documentation fixes between
releases. Development happens elsewhere, so a pull request is not merged on
GitHub. When it is accepted, the maintainers apply it to the development
branch as a commit with you as its author, rebased if needed, and it goes
through the same review and tests as every other change. The pull request is
then closed with a comment naming the release it will ship in; GitHub shows it
as closed, not merged. The release's notes (`NEWS.md`) name you, and the
release commit on GitHub carries a `Co-authored-by:` line for each contributor
to that release.

**Sign your commits (DCO).** Every commit in a pull request must carry a
`Signed-off-by: Your Name <you@example.org>` line (`git commit -s` adds it).
It certifies the [Developer Certificate of Origin](https://developercertificate.org/):
that you wrote the change, or otherwise have the right to submit it, under
the license that applies to it. A pull request without it cannot be applied.

**License of a contribution.** A change to an existing file is under that
file's license, the one on its `SPDX-License-Identifier` line. A new source
file takes the license `tools/check_spdx.areas` gives its path (the
`spdx_headers` test checks it); [LICENSE](LICENSE) explains the areas. The
standard library is under the runtime's license,
`LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime` (LGPL with the runtime
exception, so a program built with Velo may use the code under any license),
and that is the preferred home for new code: where it could live in either a
runtime or a tool area, put it in the runtime. `modules/` is under the tool
license. Under `src/velo/lang/` and `include/` the table's catch-all is the
tool, so a new runtime file there also needs its own row in the table.

## The engineering rules

Three rules shape most reviews.

1. **The language is statically typed, with no boxing.** `domain.velo` has no
   dynamically typed `any` and no boxed runtime value that survives the type
   check. When a construct cannot be typed, make it static (a type, a sum
   type, an interface); never fall back on an untyped value. Details:
   [docs/dev/language-invariants.md](docs/dev/language-invariants.md).
2. **Both backends agree.** A program runs on a bytecode VM and compiles to
   native C through one shared checker. A program one accepts, the other
   accepts; one prints what the other prints. A new construct is therefore
   not done when it parses and the checker accepts it: it must work in every
   block context in both backends, and its test must compile and run the
   generated C and compare it with the VM. Details:
   [docs/dev/adding-constructs.md](docs/dev/adding-constructs.md) and
   [docs/dev/teeth-and-parity.md](docs/dev/teeth-and-parity.md).
3. **A test has teeth.** A regression test must fail when the fix it guards is
   removed. Check that by reverting the fix in a copy of the tree and running
   the test; a test that passes either way proves nothing. Every case in
   `tests/lang_cases/` must be named by a test, or it is not run. The list of
   gates and what each one pins is
   [docs/dev/test-gates.md](docs/dev/test-gates.md).

Other conventions you will meet in review:

- The code is in layers, each its own library, and a layer depends only on
  the ones below it ([docs/dev/architecture-layers.md](docs/dev/architecture-layers.md)).
- Naming: `create`/`destroy` allocate and free, `init` works in place;
  headers include what they use ([docs/dev/conventions.md](docs/dev/conventions.md)).
  Names in the language follow [docs/lang/naming.md](docs/lang/naming.md).
- Comments say what the code cannot: an invariant, a contract, a reason. They
  do not narrate history.
- Windows (MSVC, and MinGW under wine) is kept green too
  ([docs/dev/windows-and-wine.md](docs/dev/windows-and-wine.md)).

## About references you will see in the tree

Some comments and documents cite `CLAUDE.md`. That is the maintainers'
internal guide, which is not published; the rules it holds are the ones
above and in [docs/dev/](docs/dev/README.md). Numbers written as `gitea #N`,
or as a bare `#N`, refer to the maintainers' private issue tracker. New issues
and pull requests use GitHub, and are written `github #N`.
