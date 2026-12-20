<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Expression-Decline Census (X1)

**What this is.** The census of EXPRESSION-position forms the C backend
declines (boxes to the VM) — the user-directed X1 sweep, probed at
**HEAD `6bf391c` (2026-08-18)**; every gate line number below is "as
printed by `--why-not-native` at that HEAD" (the rule TEXT is quoted
beside each so a moved line rots visibly, not silently). Each form is
probed as a *valid VM program isolated to one candidate blocker* (a
decline that boxes for an unrelated reason is a false classification).
Method: `velo --quiet-result <p>` proves VM validity and the expected
value; `velo --emit-c` classifies (exit 0 = lowers, else
`--why-not-native` names the rule). Probes: 20 across three batches;
the gap and stale-row shapes are reproduced inline, and the LOWERING
set is enumerated below so a re-census can re-probe the same 20.

**Headline: the expression surface is almost entirely native.** Of 20
probed forms, 15 lowered outright at the census HEAD (17 after XG1
closed the struct-match row and XG2 the nested-comprehension row). The lowering set, one shape each:
f-string with a method-call hole (`f"v={p.get() + 1}"`); plain slice
(`s[2:7]`); tuple construct + index (`pair()[0]` via a
`Tuple[int, str]` return); typed-binding lambda call
(`f: (int) -> int = lambda x: x * 2; f(21)`); string method chain
(`s.strip().upper()`); dict membership (`"a" in d`); chained comparison
(`a < b < c`); power (`2 ** 5`); `str(struct)` through `__str__`;
variadic same-type `max(3, 1, 4, 1, 5)`; generator-method iteration
(`for v in c.firsts()`); `Dict[int,int]` match subject
(`case {1: v}` — parity-verified, see the stale rows); forward-chain /
mutual / method-return inference forms (probed during the fixpoint
epic, same session). The genuine gaps:

## Confirmed still boxing (the X1 gaps)

| Form | Probe shape | Decline | Classification |
|---|---|---|---|
| ~~**Nested comprehension element**~~ **CLOSED (XG2, 2026-08-19; last fence removed DN2, 2026-08-23)** | `[[y for y in range(3)] for x in range(2)]` | lowers: a `velo__icomp<N>` temp per outer iteration, appended as the pointer a nested LITERAL appends (those already lowered); triple nesting recurses. NOTE the inner var is a HOISTED FUNCTION LOCAL; since gitea #626 the parser renames every comprehension binder (`y___C___<n>`), so it shares no slot with a same-named outer binding on either backend (block-scoping the C variable alone had diverged three ways, `nested_comp_shared_slot`) | NO element-type fence any more. XG2's "inner iterable must have INT elements" was stale FROM BIRTH — b235c9b added it in the same commit as the hoisted-local change that obsoleted it. DN2 deleted it after running str / List[str] / Set[str] / Dict[str,_] / Dict[enum,_] / enum / struct elements and 4-level nesting through parity+ASan. The DICT-inner fence is separate and STILL REQUIRED (a `velo_cgdict_ii *` cannot live in the `velo_list_i64 *` temp — lifted and measured: incompatible-pointer errors) |
| **Held-range iteration** (still boxes; now SELF-NAMING via XG3) | `r = range(5)` then `for i in r` | ``iterating a HELD range value does not lower — only a range(...) call written in the for header inlines`` (keyed on the range TYPE AND not-a-range-call, so the claim is true by construction) | PARKED (near-useless verdict); the named decline is the resolution |

~~The generic-message funnel~~ **SPLIT (XG3, 2026-08-19)** — the
census-named shapes now carry their own rules: held-range iteration
names the held-vs-call distinction (plus a general unsupported-iterable
message); a non-crossing spawn argument (nested container, closure,
handle, uncopyable struct — the whole disjunction) names the boundary
at the ARGUMENT's line; the sum/protocol-param arm names its
copyability; and Domain bodies gained the line-bearing generic
native_block_ok always had (the trace now reaches the failing
STATEMENT inside a `with Domain()` instead of stopping at the `with` —
the gap the gate's own comment recorded; the trace reaches the
statement IN ADDITION TO the `with` — both lines print). The two
census-named shapes (held-range, spawn-arg boundary) and the
Domain-body generic are pinned by why_not_native system rows with
negatives; the sum/protocol copyability and unsupported-iterable
messages are backstops without pins yet. The catch-alls REMAIN for
genuinely unnamed shapes — split further as new census rows land on
them.

## Stale prior-census rows found CLOSED by this sweep

(The prior census is an out-of-repo working note; these corrections
stand on their own probes.)

- **`Dict[int,int]` match subject now LOWERS** — probe:
  `match d: case {1: v}` runs, emits, and parity-verifies
  (`PARITY ok`, review-run).
- **Value `or`/`and` with a call LHS is now a CHECKER ERROR**, not a
  box: `y = g(0) or 8080` → "an 'and'/'or' operand must be a bool … the
  language has no truthiness". The no-truthiness rule subsumed the old
  row.
- **Concrete-struct match subject — CLOSED (XG1, 2026-08-19)**: lowers
  as the degenerate one-variant form of the sum machinery (no tag; the
  NULL guard and the same-struct discriminator are the load-bearing
  halves — a sibling-struct arm and cross-arm capture-type reuse both
  DECLINE, review-caught divergence/miscompile classes). Parking arms
  and generator matches lower through the goto machines (#869). Parity+ASan
  pinned both ways.

## Checker rejections met while probing (rules, not gaps)

These reject on BOTH backends identically — the correct static posture,
listed so the next census does not re-probe them: float `%` ("requires
integer operands"); `@has_method` and friends per their contracts; the
`!` error-half naming rule (`error struct` types only).

## Expression-adjacent residue — REVIEW-PROBED at 6bf391c

The first draft of this section carried seven rows copied from an
out-of-repo working note without probing; the review found FOUR of them
false at this very HEAD — the exact staleness class this census warns
about, inside the census. As re-probed:

- **Still declining (confirmed):** closure/value-task (`CT_FUNC`)
  crossing any task boundary; nested-container (`List[List[int]]`)
  crossing a boundary (since gitea #715 both the annotated and the
  unannotated await form get the boundary message).
- **The `r = await h` bind required an annotation to lower (until
  gitea #715, #546 G6).** An unannotated bind is now typed by the
  checker's recorded await type and lowers like the annotated one; a
  non-crossing result gets the boundary message either way (pinned by
  the why_not_native_await_* system rows). SUPERSEDED history: the
  wrong-cause decline this census reported (the boundary message blaming
  an int result that crosses fine) was first fixed by printing ``this
  `await` binding is unannotated … annotate the bind``; #715 removed
  that decline, since the type was never unknown.
- **CLOSED or GONE, contrary to the old note:** `try`/`except` no
  longer exists at all (errors are values — the checker says so);
  float-valued container `==` and same-sum `==` both LOWER
  (docs/release-0.1.0.md records DONE 2026-08-06, with pins);
  `Set[bool]` LOWERS (pinned by tests/lang_cases/codegen/'s
  set-bool case and test_lang_codegen).

## Maintenance

Re-run the probes against a new HEAD before citing this census — two of
its predecessor's rows were stale within weeks, and this doc's own
first draft shipped four more (caught in review). The decline-rule
inventory at 6bf391c: **77 `CG_DECLINE` sites, 72 distinct messages**
(a single-line grep misses 16 multi-line invocations, including the
4177 catch-all itself); count with
`grep -A2 -hE 'CG_DECLINE\(' src/velo/lang/codegen*.c | grep -oE '"[^"]*"' | sort -u | wc -l`
and treat the number as approximate across formatting.
