# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Negative gate tests use fake headers/tool output, not arm64e build products."""
import struct
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from audit import check


class Arm64Policy(unittest.TestCase):
    def check_fixture(self, subtype=0, metadata="", mnemonic="ret"):
        with tempfile.TemporaryDirectory() as folder:
            p = Path(folder) / "fixture"
            original = struct.pack("<III", 0xfeedfacf, 0x100000c, subtype)
            p.write_bytes(original)
            with patch("audit.sp.check_output", side_effect=[metadata, "  100: " + mnemonic]):
                try:
                    check(p)
                finally:
                    self.assertEqual(original, p.read_bytes())

    def test_plain(self):
        self.check_fixture()

    def test_subtype(self):
        with self.assertRaises(RuntimeError):
            self.check_fixture(subtype=2)

    def test_auth_metadata(self):
        for word in ("ARM64_RELOC_AUTHENTICATED_POINTER", "__auth_got", "__AUTH_CONST"):
            with self.subTest(word=word), self.assertRaises(RuntimeError):
                self.check_fixture(metadata=word)

    def test_a76_atomic_baseline(self):
        for op in ("ldapur", "ldapurb", "ldapursw", "stlur", "stlurb", "stlurh"):
            with self.subTest(op=op), self.assertRaisesRegex(RuntimeError, "RCpc2"):
                self.check_fixture(mnemonic=op)
        self.check_fixture(mnemonic="ldapr")

    def test_instruction(self):
        for op in ("pacibsp", "autiasp", "xpaclri", "braa", "blrab", "retab", "ldraa"):
            with self.subTest(op=op), self.assertRaises(RuntimeError):
                self.check_fixture(mnemonic=op)


if __name__ == "__main__":
    unittest.main()
