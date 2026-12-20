# `examples/data/` — the classifier corpus

## `sms_sample.tsv`

**This file is SYNTHETIC.** It is 300 hand-templated, machine-generated
lines in the same shape as the real corpus below (`label<TAB>text`, labels
`ham`/`spam`, no header row) — 260 ham and 40 spam, generated from a small
set of obviously-fake message templates (`"win cash now click this link to
claim your prize"`, `"can you pick up milk and eggs on the way home"`, and
so on) with a fixed seed. **No line in it is a real SMS message from the
real corpus or from anyone.** Its only job is to give
`datasets.velo`'s reader, tokenizer, vectorizer and split a small,
ASCII-only, license-free fixture to run against in a ctest case and in
`examples/datasets_demo.velo`. Its exact content and line count are *not*
representative of the real corpus's vocabulary, message length, or
ham/spam ratio.

SHA-256 of the file as generated for this slice (verify with
`sha256sum examples/data/sms_sample.tsv`), so a future edit to this fixture
is a visible, deliberate diff rather than a silent content change:

```
e1614fcda48cf9042df2036ef9e8ad59ca710701a9fc7cd706faa09c1a11a74b  sms_sample.tsv
```

## The real corpus (not vendored)

**UCI SMS Spam Collection** — 5,574 real SMS messages labelled `ham`/`spam`,
the same `label<TAB>text` shape as the sample above (one message per line,
no header).

- Citation (DEC-CLS-3, `docs/classifier-app-design.md`): Almeida, T. &
  Hidalgo, J. (2011). *SMS Spam Collection* [Dataset]. UCI Machine Learning
  Repository. https://doi.org/10.24432/C5CC84
- Licence: **Creative Commons Attribution 4.0 International (CC BY 4.0)** —
  permits redistribution and adaptation with attribution, which is why the
  300-line *sample* above may be vendored at all; the full 5,574-line corpus
  is not vendored here because it is bigger than this fixture needs to be
  and because a fetched-and-checksummed copy is the more honest thing to
  train a real model on.
- Download: https://doi.org/10.24432/C5CC84 (the UCI repository page links
  the archive; it unpacks to a single `SMSSpamCollection` file in the same
  `label<TAB>text` shape as `sms_sample.tsv` above).
- Expected size: **5,574 lines**.
- Expected checksum: **fill this in after downloading** —
  `sha256sum SMSSpamCollection` — and record it here, so a silently
  different or corrupted download is caught rather than trained on:

  ```
  sha256  <fill in after downloading>  SMSSpamCollection
  ```

Neither `classifier_train.velo`'s system row nor any `assert_codegen` case
in this tree touches the real corpus — a test that needs a network fetch is
not a test (DEC-CLS-3). Every ctest case and `examples/datasets_demo.velo`
run against `sms_sample.tsv` only.
