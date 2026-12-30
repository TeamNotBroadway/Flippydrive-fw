"""Check the two compressed GameCube layouts and their source annotations."""
import gzip
from hashlib import sha256
import lzma
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import analyze_named as named


class EmbeddedPrograms(unittest.TestCase):
    def setUp(self):
        scratch = TemporaryDirectory(dir=Path(__file__).resolve().parent)
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name)
        paths = patch.object(named, "paths", side_effect=lambda name: (name, self.root / name, None))
        paths.start()
        self.addCleanup(paths.stop)
        hashes = patch.dict(named.RELEASE, {}, clear=True)
        hashes.start()
        self.addCleanup(hashes.stop)

    def write(self, name, data):
        (self.root / name).write_bytes(data)
        named.RELEASE[name] = sha256(data).hexdigest()

    def test_cubeboot_member_includes_header(self):
        program = b"H" * 256 + b"test program"
        self.write("cubeboot", bytes(0x16c0) + gzip.compress(program) + b"padding")
        self.write("cubeboot-inner", program)
        self.assertEqual(named.release_image("cubeboot-inner"), program)
        self.write("cubeboot-inner", bytes(256) + program[256:])
        with self.assertRaisesRegex(ValueError, "embedded DOL"):
            named.release_image("cubeboot-inner")

    def test_swiss_member_omits_header(self):
        program = b"code and initialized data"
        self.write("swiss-gc", bytes(0x3700) + lzma.compress(program) + b"padding")
        self.write("swiss-inner", b"H" * 256 + program)
        self.assertEqual(named.release_image("swiss-inner")[256:], program)
        self.write("swiss-inner", b"H" * 256 + program + b"extra")
        with self.assertRaisesRegex(ValueError, "embedded executable"):
            named.release_image("swiss-inner")

    def test_container_hash_is_also_required(self):
        self.write("cubeboot", bytes(0x16c0) + gzip.compress(b"menu"))
        self.write("cubeboot-inner", b"menu")
        (self.root / "cubeboot").write_bytes(b"stale container")
        with self.assertRaisesRegex(ValueError, "release input"):
            named.release_image("cubeboot-inner")

    def test_swiss_cached_and_physical_layout(self):
        start = 0x802545e0
        stub = bytes(0x70) + bytes.fromhex("4c000064")
        code = stub + b"startup"
        sections = [(".text0", start, code, True), (".data0", start + 128, b"data", False)]
        loads = [(a - 0x80000000, a, body) for _, a, body, _ in sections]
        physical, bss = named.swiss_layout(sections, (start + 160, 8), start, loads)
        self.assertEqual(physical[0][1], 0x2545e0)
        self.assertEqual(physical[-1], (".cached", start, stub, True))
        self.assertEqual(bss, (0x254680, 8))
        loads[1] = (0x254660, start + 128, b"bad")
        with self.assertRaisesRegex(ValueError, "regions disagree"):
            named.swiss_layout(sections, (start + 160, 8), start, loads)

    def test_export_uses_exact_elf_and_sanitized_c_names(self):
        (self.root / "symbols.tsv").write_text("0x002556a0\tupdate.isra.0\tapp\telf\t8\n")
        (self.root / "functions.tsv").write_text("0x002556a0\t8\tupdate.isra.0\tapp\n")
        (self.root / "app.c").write_text("// 0x002556a0, 8 bytes\nvoid update_isra_0(void) {}\n")
        required = {0x2556a0: "update.isra.0"}
        self.assertEqual(named.check_export(self.root, required), 1)
        (self.root / "functions.tsv").write_text("0x002556a0\t8\tupdate_isra_0\tapp\n")
        with self.assertRaisesRegex(ValueError, "missing named functions"):
            named.check_export(self.root, required)


if __name__ == "__main__":
    unittest.main()
