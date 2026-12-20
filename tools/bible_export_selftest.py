#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""ctest `bible_export_index` (gitea #956 B1): tools/bible_export_index.py on
the checked-in tiny checkpoint writes exactly the checked-in index, its
--check agrees, and a damaged index or checkpoint is refused.

Needs torch and safetensors. Without them this exits 77 (ctest SKIP): a CI
box need not have the ML stack. $VELO_BIBLE_PYTHON names an interpreter that
has it (the prototype's venv); this script re-runs itself under it when the
current one lacks torch.
"""
import os
import shutil
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
FIX = os.path.join(os.path.dirname(HERE), "tests", "fixtures", "bible")
sys.path.insert(0, HERE)


def have_stack():
    """True when this interpreter can import torch and safetensors."""
    try:
        import safetensors.torch  # noqa: F401
        import torch  # noqa: F401
    except ImportError:
        return False
    return True


if not have_stack():
    alt = os.environ.get("VELO_BIBLE_PYTHON")
    if alt and not os.environ.get("VELO_BIBLE_SELFTEST_REEXEC"):
        os.environ["VELO_BIBLE_SELFTEST_REEXEC"] = "1"
        if not os.path.exists(alt):
            print(f"bible_export_index: VELO_BIBLE_PYTHON={alt} not found")
            sys.exit(1)
        os.execv(alt, [alt] + sys.argv)
    print("bible_export_index: no torch/safetensors here, skipping")
    sys.exit(77)

import torch  # noqa: E402
import bible_export_index as exp  # noqa: E402
import bible_make_fixture as fx  # noqa: E402

PT = os.path.join(FIX, "tiny_matcher.pt")


def read(path):
    """The file's bytes."""
    with open(path, "rb") as f:
        return f.read()


class ExportTest(unittest.TestCase):
    """The exporter against the checked-in fixture."""

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="bible_export_")
        self.addCleanup(shutil.rmtree, self.dir)

    def export(self, ck=None):
        """Export `ck` (default: the fixture file) into self.dir."""
        path = PT
        if ck is not None:
            path = os.path.join(self.dir, "ck.pt")
            torch.save(ck, path)
        out = os.path.join(self.dir, "out")
        exp.write(path, out)
        return path, out

    def test_writes_the_checked_in_files(self):
        _, out = self.export()
        for name in (exp.ST_NAME, exp.TXT_NAME):
            self.assertEqual(read(os.path.join(out, name)),
                             read(os.path.join(FIX, name)), name)

    def test_check_accepts_the_checked_in_files(self):
        self.assertEqual(exp.main(["x", "--check", PT, FIX]), 0)

    def test_fixture_is_what_the_script_makes(self):
        ck = fx.make_checkpoint()
        want, have = exp.build(ck, "0"), exp.build(torch.load(
            PT, weights_only=True), "0")
        for name, t in want[0].items():
            if t.dtype == torch.float32:
                self.assertTrue(torch.allclose(t, have[0][name], rtol=0,
                                               atol=1e-6), name)
            else:
                self.assertTrue(torch.equal(t, have[0][name]), name)
        self.assertEqual(want[2], have[2])

    def test_check_refuses_a_flipped_byte(self):
        shutil.copy(os.path.join(FIX, exp.TXT_NAME), self.dir)
        raw = bytearray(read(os.path.join(FIX, exp.ST_NAME)))
        raw[-1] ^= 0x01
        with open(os.path.join(self.dir, exp.ST_NAME), "wb") as f:
            f.write(raw)
        with self.assertRaises(exp.ExportError):
            exp.check(PT, self.dir)

    def test_check_refuses_an_edited_line(self):
        shutil.copy(os.path.join(FIX, exp.ST_NAME), self.dir)
        text = read(os.path.join(FIX, exp.TXT_NAME)).replace(b"Psalms", b"Psalm")
        with open(os.path.join(self.dir, exp.TXT_NAME), "wb") as f:
            f.write(text)
        with self.assertRaises(exp.ExportError):
            exp.check(PT, self.dir)

    def test_refuses_a_missing_key(self):
        ck = fx.make_checkpoint()
        del ck["idf_dict"]
        with self.assertRaisesRegex(exp.ExportError, "lacks keys: idf_dict"):
            self.export(ck)

    def test_refuses_a_tab_or_newline_in_a_string(self):
        for bad in ("a\tb", "a\nb", "a\rb"):
            ck = fx.make_checkpoint()
            ck["records"][3]["text"] = bad
            ck["verses"][3] = bad
            with self.assertRaisesRegex(exp.ExportError, "tab, newline"):
                self.export(ck)
        ck = fx.make_checkpoint()
        for r in ck["records"]:
            if r["book_idx"] == 1:
                r["book_name"] = "Psa\tlms"
        with self.assertRaisesRegex(exp.ExportError, "tab, newline"):
            self.export(ck)

    def test_refuses_a_term_with_a_newline(self):
        ck = fx.make_checkpoint()
        ck["vocab"]["bad\nterm"] = ck["vocab"].pop("god")
        ck["idf_dict"]["bad\nterm"] = ck["idf_dict"].pop("god")
        with self.assertRaisesRegex(exp.ExportError, "tab, newline"):
            self.export(ck)

    def test_refuses_an_inconsistent_checkpoint(self):
        ck = fx.make_checkpoint()
        ck["verse_embs"] = ck["verse_embs"][:-1]
        with self.assertRaises(exp.ExportError):
            self.export(ck)
        ck = fx.make_checkpoint()
        for r in ck["records"]:
            if r["book_idx"] == 0:
                r["testament"] = "nt"
        with self.assertRaisesRegex(exp.ExportError, "old testament"):
            self.export(ck)
        ck = fx.make_checkpoint()
        ck["i_tensor"][0, 0] = 99
        with self.assertRaisesRegex(exp.ExportError, "row out of range"):
            self.export(ck)

    def test_weights_only_refuses_a_pickle_with_code(self):
        path = os.path.join(self.dir, "evil.pt")
        torch.save({"x": os.getcwd}, path)
        with self.assertRaisesRegex(exp.ExportError, "weights_only"):
            exp.load_checkpoint(path)

    def test_tensors_match_an_independent_oracle(self):
        ck = torch.load(PT, weights_only=True)
        t, _, _ = exp.build(ck, "0")
        n, v = ck["shape"]
        dense = torch.zeros(n, v)
        for c in range(v):
            lo, hi = int(t["lex_start"][c]), int(t["lex_start"][c + 1])
            dense[t["lex_verse"][lo:hi], c] = t["lex_value"][lo:hi]
        want = torch.sparse_coo_tensor(ck["i_tensor"], ck["v_tensor"],
                                       ck["shape"]).to_dense()
        self.assertTrue(torch.equal(dense, want))
        self.assertTrue(torch.equal(t["negation"],
                                    ck["negation_tensor"].float()))
        for key, field in (("book", "book_idx"), ("chapter", "chapter"),
                           ("verse_num", "verse_num")):
            self.assertEqual(t[key].tolist(),
                             [r[field] for r in ck["records"]])

    def test_only_f32_and_i64_tensors(self):
        tensors, meta, _ = exp.build(torch.load(PT, weights_only=True), "0")
        self.assertEqual({t.dtype for t in tensors.values()},
                         {torch.float32, torch.int64})
        self.assertEqual(meta["format"], "velo-bible-index-1")


if __name__ == "__main__":
    unittest.main()
