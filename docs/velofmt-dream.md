<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# velofmt in the dream dialect — a comparison study

The same program as `apps-velo/velofmt.velo` (slice 1: the lexer + token
dump), restated in a fictional dialect of velo where every papercut hit
while writing slice 1 has the feature the author wished for. **Not
compilable.** Every divergence from real velo is tagged `D1..D9` and judged
in the comparison at the end — including the ones that turn out to exist in
velo already and were simply underused.

The point of the exercise: separate "the language needs X" from "slice 1
didn't use X" before spending backend work. Written 2026-07-24, immediately
after slice 1 shipped.

## The dream listing

```python
# velofmt — slice 1 in the dream dialect.
"""velofmt: lex velo source from stdin into a token dump."""

@derive[name]                                   # D1: KIND.name -> "KW_TASK"
enum Tok:
    EOF, NEWLINE, INDENT, DEDENT, COMMENT       # D2: comma-grouped members
    IDENT, INT, FLOAT, STRING, FSTRING, RSTRING, CHAR, DURATION
    KW_TASK, KW_ASYNC, KW_STRUCT, KW_PROTOCOL, KW_DEF, KW_RETURN
    KW_IF, KW_ELIF, KW_ELSE, KW_FOR, KW_IN, KW_WHILE, KW_BREAK
    KW_CONTINUE, KW_PASS, KW_SPAWN, KW_INSIDE, KW_WITH, KW_AS
    KW_LAMBDA, KW_SELECT, KW_CASE, KW_MATCH, KW_TIMEOUT
    KW_IMPORT, KW_TRUE, KW_FALSE, KW_NONE, KW_AND, KW_OR, KW_NOT
    KW_AWAIT, KW_TRY, KW_EXCEPT, KW_FINALLY, KW_RAISE, KW_FROM
    KW_ENUM, KW_TYPE, KW_CONST
    PLUS, MINUS, STAR, STARSTAR, SLASH, SLASHSLASH, PERCENT
    AMP, PIPE, CARET, TILDE, SHL, SHR
    ASSIGN, EQ, NE, LT, LE, GT, GE, PLUSEQ, MINUSEQ, ARROW
    LPAREN, RPAREN, LBRACKET, RBRACKET, LBRACE, RBRACE
    COLON, COMMA, DOT, AT, ERROR

const KEYWORDS: Set[str] = {                    # D3: const aggregate +
    "task", "async", "struct", "protocol",      #     bracket continuation
    "def", "return", "if", "elif", "else",      #     (gap G2)
    "for", "in", "while", "break", "continue",
    "pass", "spawn", "inside", "with", "as",
    "lambda", "select", "case", "match",
    "timeout", "sleep", "import", "true",
    "false", "None", "and", "or", "not",
    "await", "try", "except", "finally",
    "raise", "from", "enum", "type", "const",
}

struct Token:
    kind: Tok
    text: str
    line: int
    col: int

struct LexError:
    msg: str
    line: int
    col: int

struct Lexer:
    src: str
    i: int = 0                                  # D4: field defaults —
    line: int = 1                               #     Lexer(src) suffices
    ls: int = 0
    indents: List[int] = [0]

    def cur(self) -> str:
        return self.src[self.i]

    def take(mut self, n: int) -> str:
        self.i += n
        return self.src[self.i - n:self.i]

    def col(self) -> int:
        return self.i - self.ls + 1

    def tokens(mut self) -> yields Token:       # D5: generator task — the
        n: int = len(self.src)                  #     runtime IS coroutines
        while self.i < n:
            self.ls = self.i
            mut has_tab: bool = False
            while self.i < n and self.cur() in {" ", "\t", "\r"}:
                has_tab = has_tab or self.cur() == "\t"
                self.i += 1
            if self.i < n and self.cur() == "\n":
                self.i += 1
                self.line += 1
                continue
            if self.i < n and self.cur() == "#":
                yield self.comment_token()
                continue
            if self.i >= n:
                break
            if has_tab:
                raise LexError("tab in indentation", self.line, 1)
            yield from self.layout_tokens()     # D5: yield from
            yield from self.line_tokens()
        while len(self.indents) > 1:
            self.indents.pop()
            yield Token(Tok.DEDENT, "", self.line, 1)
        yield Token(Tok.EOF, "", self.line, 1)

    def line_tokens(mut self) -> yields Token:
        n: int = len(self.src)
        while True:
            while self.i < n and self.cur() in {" ", "\r"}:
                self.i += 1
            if self.i >= n or self.cur() == "\n":
                break
            if self.cur() == "#":
                yield self.comment_token()
                break
            col: int = self.col()
            start: int = self.i
            c: char = self.src[self.i]          # D6: char-typed indexing +
            if c.is_digit():                    #     char-class methods
                yield self.number(start, col)
            elif c.is_ident_start():
                yield self.ident_or_prefixed_string(start, col)
            elif c == '"':
                yield self.string(start, col)
            elif c == '\'':
                yield self.char_lit(start, col)
            else:
                match self.src[self.i:self.i + 2]:
                    case "->": yield self.op(Tok.ARROW, 2, col)   # D7: one-
                    case "<=": yield self.op(Tok.LE, 2, col)      # line arms
                    case ">=": yield self.op(Tok.GE, 2, col)
                    case "==": yield self.op(Tok.EQ, 2, col)
                    case "!=": yield self.op(Tok.NE, 2, col)
                    case "+=": yield self.op(Tok.PLUSEQ, 2, col)
                    case "-=": yield self.op(Tok.MINUSEQ, 2, col)
                    case "<<": yield self.op(Tok.SHL, 2, col)
                    case ">>": yield self.op(Tok.SHR, 2, col)
                    case "**": yield self.op(Tok.STARSTAR, 2, col)
                    case "//": yield self.op(Tok.SLASHSLASH, 2, col)
                    case _:
                        match c:
                            case '+': yield self.op(Tok.PLUS, 1, col)
                            # … the one-char family, same shape …
                            case _:
                                raise LexError(f"unexpected character {c}",
                                               self.line, col)
        yield Token(Tok.NEWLINE, "", self.line, self.col())
        if self.i < n and self.cur() == "\n":
            self.i += 1
            self.line += 1

    def ident_or_prefixed_string(mut self, start: int, col: int) -> Token:
        c: char = self.src[self.i]
        if c in {'f', 'r'} and self.peek2() == '"':
            return self.string(start, col)      # prefixed: one token
        while self.i < len(self.src) and self.src[self.i].is_ident_char():
            self.i += 1
        name: str = self.src[start:self.i]
        if name.startswith("velo__") or "___" in name:
            raise LexError(f"reserved spelling in {name}", self.line, col)
        kind: Tok = Tok.KW_TASK.from_keyword(name) if name in KEYWORDS
                    else Tok.IDENT               # D8: enum value from name
        return Token(kind, name, self.line, col)

    # number()/string()/char_lit()/comment_token()/layout_tokens(): the same
    # maximal-munch logic as the real file — elided here; the interesting
    # deltas are all visible above.

task main(args: List[str]) -> None:             # D9: argv + None main =
    """Dump the token stream of the .velo source on stdin."""  # exit status,
    for t in Lexer(read(stdin())).tokens():     # no result print (gap G5)
        print(f"{t.line}:{t.col} {t.kind.name} \"{esc(t.text)}\"")
```

## The comparison, honestly scored

### Category A — claimed "velo has it today"; slice 1.5 PROBED each claim

The first draft of this table asserted all four rows from the language
docs. The slice-1.5 probes (`--emit-c` on minimal programs) split them:

| Dream element | Probe verdict |
|---|---|
| `struct Lexer` + methods mutating `self` | **Half-true → gap G6, since CLOSED — and the first diagnosis was wrong.** Self-mutation was native all along; the blocker was the *void method call* (`call_returns_void` covered only task calls, so `c.advance()` on a `-> None` method declined the program). Gate instrumentation found it; fixed same day; the method-style Lexer is now native (pinned by `void_method_call`). |
| `raise LexError(...)` + typed `except` | **True — probed native and ADOPTED in slice 1.5**: the `fail_at` int-sentinel plumbing is gone; errors raise a `LexError{msg,line,col}` and `main` catches it typed, preserving the ERROR-then-EOF dump contract. |
| `match` on strings, or-patterns | **Half-true → gap G7.** The VM matches string literals; the C backend has no string-literal pattern arm (int/enum/struct/list/dict patterns lower). The operator if-chains stay. |
| Char literals `'x'`, `s.chars()` | Exist (unprobed for lowering depth; slice 1's str-of-len-1 idiom kept). |

**Amended lesson: half of "the language already has it" was itself a
stale-prose claim — the VM has it; the native path doesn't. Same probe
discipline applies to capability claims about velo as about gaps.**

### Category B — already gap-logged; the dream just confirms the priority

| Dream element | Gap |
|---|---|
| D3 bracket continuation (the `KEYWORDS` literal) | **G2** — the single loudest ergonomic cost in slice 1 (41 `.add` lines). The dream listing makes the payoff visible: the table reads like data. |
| D9 `-> None` main → exit status, no result print | **G5** — mandatory for filter-style apps; every harness currently strips a line. |
| D9 `args: List[str]` | Friction note — a formatter eventually wants `velofmt file.velo` in place of stdin-only. |

### Category C — new proposals, ranked by (payoff ÷ language cost)

1. **D5 generator tasks (`yields T` / `yield` / `yield from`) — SHIPPED
   2026-07-24 with collecting semantics** (a parse-time desugar to List[T];
   lazy streaming on the coroutine runtime stays the upgrade path, surface
   unchanged). The original case: The
   biggest structural win, and the most *velo-native* feature imaginable:
   the runtime is stackless coroutines — `yield` is a surface spelling of
   what a task's `run_fn` already does. It dissolves slice 1's central
   design tension (stream vs. accumulate): the lexer streams, the consumer
   *chooses* to collect. It also composes the whole future formatter as a
   pipeline (`lex → parse → print`), which is precisely the shape a
   self-hosted backend wants. Real design cost: gate/emitter for suspension
   points in both backends — but the async state-machine lowering already
   builds exactly this machinery for `sleep`/`await`.
2. **D1 `@derive[name]` on enums — SHIPPED 2026-07-24** (a hidden
   member-name task + a `str(v)` rewrite; native if-chain body; cross-module
   via the dotted path). The original case: Kills the string-kind hack (`"KW_TASK"`
   everywhere) — kinds become a real `enum` with a derived `.name`. The
   meta layer has the precedent (`@derive[iter]`); an enum's names are
   compile-time data, so it folds to a static C table. Cheap, high-value.
3. **D3b `const` aggregates.** `const KEYWORDS: Set[str] = {…}` — a
   compile-time-frozen collection emitted as static data, no runtime
   build-up. Pairs with G2; without continuation it's much less attractive.
4. **D4 struct field defaults.** `Lexer(src)` instead of
   `Lexer(src, 0, 1, 0, [0])`. Small parser+checker feature, everyday
   payoff.
5. **D6 char-typed indexing + char-class methods.** `src[i]` as `char`,
   `c.is_digit()`. Nice, but the str-of-len-1 idiom works; ranked low.
6. **D2/D7 (comma enum members, one-line case arms).** Cosmetic; only
   worth it if the parser touches those productions anyway.
7. **D8 (`from_keyword`)** — listed for honesty, judged **against**: it is
   string→enum reflection at runtime, which cuts against the static-first
   grain. With D1 + a `Dict[str, Tok]` const table it is unnecessary.

### What the dream deliberately does NOT contain

No optionals/`Result`, no operator overloading, no regex-literal lexer
tables, no macros beyond the existing `@` layer. Each would be a new design
axis, and nothing in this app needed them — a useful negative result.

### Bottom line

Slice-1-in-dream is roughly **40% shorter** and reads like the C lexer's
spec. But the delta decomposes as: ~half available today (Category A — a
refactor, guarded by the existing parity net), the loudest single item
already logged (G2), and one genuinely new headline feature worth backlog
consideration: **generator tasks**, which the coroutine runtime is already
shaped for.
