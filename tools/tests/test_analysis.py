"""Regression tests for the RP2040 release comparisons, independent of the SDK."""
from pathlib import Path
import struct
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import callseq
import equiv
import exact_summary
import symmatch
from rp_exact import Placer, R_ARM_ABS32


class ObjectLabels(unittest.TestCase):
    def test_home_build_objects_have_portable_labels(self):
        home = Path.cwd() / "fd-build" / "isolated" / "home"
        with patch.object(Path, "home", return_value=home):
            obj = "fd-build/toolchain/devkitpro/devkitPPC/powerpc-eabi/lib/crtmain.o"
            self.assertEqual(symmatch.object_label(home / obj), obj)
            other = home / "fd-build-other" / "custom.o"
            self.assertEqual(symmatch.object_label(other), other.as_posix())
            self.assertEqual(symmatch.object_label(Path("ref/test.obj")), "ref/test.obj")


class ThumbComparison(unittest.TestCase):
    def test_forward_and_reverse_veneers(self):
        # BL +4 at PC reaches the veneer at PC+8, which loads a Thumb address.
        for src, dest in ((0x10090000, 0x20000000), (0x20000000, 0x10090000)):
            code = struct.pack("<HHHH", 0xf000, 0xf802, 0x4770, 0xbf00)
            code += callseq.VENEER + struct.pack("<I", dest | 1)
            self.assertEqual(callseq.theirs([(src, code)], src, 6, {dest: "callee"}), ["callee"])

    def test_invalid_veneer_and_unknown_calls_do_not_match(self):
        pc = 0x10008000
        code = bytes.fromhex("00f002f8704700bf") + callseq.VENEER + struct.pack("<I", 0x20000000)
        actual = callseq.theirs([(pc, code)], pc, 6, {0x20000000: "callee"})
        self.assertEqual(actual, ["?10008008"])
        self.assertEqual(callseq.distance(["callee"], actual), 1)
        self.assertEqual(callseq.distance(["?10008008"], actual), 1)

    def test_literal_looking_like_bl_is_data(self):
        pc = 0x20000000
        # LDR r0, [pc] loads the four bytes just after BX lr.
        code = bytes.fromhex("0048704700f002f8")
        self.assertEqual(callseq.theirs([(pc, code)], pc, len(code), {}), [])

    def test_aliases_and_swapped_calls(self):
        self.assertEqual(callseq.distance(["malloc", "foo"], ["__wrap_malloc", "bar|foo"]), 0)
        self.assertEqual(callseq.distance(["first", "last"], ["last", "first"]), 2)

    def test_literal_skipped_by_objdump(self):
        pc = 0x20004bb0
        # Consecutive pool words straddle what objdump would decode as a
        # four-byte instruction at 0x20004bba, crossing the second literal.
        code = bytes.fromhex("01480249704700bf") + struct.pack("<II", 0xff000000, 0x50200010)
        with patch.object(equiv, "disasm", return_value=[]) as mock_disasm:
            _, literals = equiv.theirs([(pc, code)], pc, pc + len(code))
        self.assertEqual(literals, [0xff000000, 0x50200010])
        self.assertEqual(mock_disasm.call_args.args[0][8:], b"\x00\xbf" * 4)

    def test_missing_pool_word_fails(self):
        with self.assertRaisesRegex(ValueError, "past function end"):
            equiv.theirs([(0, bytes.fromhex("01487047"))], 0, 4)


class JumpTables(unittest.TestCase):
    def test_table_located_by_compiled_offsets_and_independent_function_vma(self):
        addends = (12, 28, 12, 72)
        addr = 0x2000178c
        raw = struct.pack("<4I", *addends)
        expected = struct.pack("<4I", *(addr + a for a in addends))
        image = SimpleNamespace(data=b"...." + expected, vma=lambda offset: 0x10000000 + offset)
        obj = SimpleNamespace(path="test.o", secs=[{}, {}, {"align": 4}],
                              syms=[{"bind": 0, "shndx": 1, "value": 0, "name": ""}],
                              rels={2: [(i, R_ARM_ABS32, 0, 0) for i in range(0, len(raw), 4)]},
                              bytes=lambda i: raw, mask=lambda i: bytearray([1] * len(raw)))
        placer = Placer(image, [obj])
        self.assertIsNone(placer.search(obj, 2))
        placer.seed(("sec", obj.path, 1), addr, "function map")
        self.assertEqual(placer.search(obj, 2), 0x10000004)
        image.data += expected
        self.assertIsNone(placer.search(obj, 2))
        image.data = expected[:-4] + bytes(4)
        self.assertIsNone(placer.search(obj, 2))


class CoverageChecks(unittest.TestCase):
    def test_shared_constructor_belongs_to_the_application(self):
        self.assertEqual(exact_summary.component("sysclk.c.o", set()), "Application (decompiled)")
        self.assertEqual(exact_summary.component("clocks.c.o", set()), "pico-sdk 2.1.1")

    def setUp(self):
        self.img = "main-ode"
        path = Path(exact_summary.ROOT) / "syms" / "main-ode.src.tsv"
        self.rows = [[*line.split()[:2], "C", "test.c"] for line in path.read_text().splitlines()]

    def test_clean_build_and_wrong_vma(self):
        exact_summary.check_coverage(self.img, self.rows, [])
        self.rows[0][0] = "0x0"
        with self.assertRaises(SystemExit):
            exact_summary.check_coverage(self.img, self.rows, [])

    def test_missing_or_duplicated_body(self):
        for bad in (self.rows[1:], self.rows + [self.rows[-1]]):
            with self.assertRaises(SystemExit):
                exact_summary.check_coverage(self.img, bad, [])

    def test_formerly_matched_body_cannot_disappear(self):
        self.rows[0][2] = "original"
        with self.assertRaises(SystemExit):
            exact_summary.check_coverage(self.img, self.rows, [])

    def test_unexpected_fallback_is_rejected_even_if_image_matches(self):
        with self.assertRaises(SystemExit):
            exact_summary.check_coverage(self.img, self.rows, [(0x10080000, 1)])

    def test_individual_range_limits_cannot_be_traded(self):
        addr, name = self.rows[0][:2]
        start = int(addr, 16)
        permitted = {name: (start, start + 8, 4)}
        with patch.object(exact_summary, "OPEN_RANGES", permitted):
            with self.assertRaises(SystemExit):
                exact_summary.check_coverage(self.img, self.rows, [(start, 1)])
            self.rows[0][2] = "original"
            exact_summary.check_coverage(self.img, self.rows, [(start, 4)])
            for gaps in ([], [(start, 5)], [(start + 7, 2)], [(start, 2), (start + 1, 2)]):
                with self.assertRaises(SystemExit):
                    exact_summary.check_coverage(self.img, self.rows, gaps)


if __name__ == "__main__":
    unittest.main()
