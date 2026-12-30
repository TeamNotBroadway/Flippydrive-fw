"""Independent structure checks for the 1.4.6 recovery writer. No release files."""
from contextlib import redirect_stderr
from io import StringIO
from pathlib import Path
import struct
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

with patch.object(sys, 'path', [str(Path(__file__).resolve().parents[1]), *sys.path]):
    import build_recovery as recovery


class RecoveryTests(unittest.TestCase):
    def test_volume_and_fat_chain(self):
        image = recovery.filesystem_header(0x2D5200)
        self.assertEqual(len(image), 0x9000)
        self.assertEqual(image[510:512], b"\x55\xaa")
        self.assertEqual(image[3:11], b"mkfs.fat")
        self.assertEqual(image[43:62], b"FLIPPYDRIVEFAT12   ")
        self.assertEqual(struct.unpack_from("<HBHBHHBH", image, 11),
                         (4096, 1, 1, 1, 512, 3328, 248, 2))
        # Read back alternating 12-bit entries independently in pairs.
        links = []
        for offset in range(0x1000, 0x3000 - 2, 3):
            a, b, c = image[offset:offset + 3]
            links.extend((a | (b & 15) << 8, b >> 4 | c << 4))
        self.assertEqual(links[:4], [0xFF8, 0xFFF, 0xFFF, 0xFFF])
        self.assertEqual(links[4:729], list(range(5, 730)))
        self.assertEqual(links[729], 0xFFF)
        self.assertFalse(any(links[730:]))
        # Last cluster has 0x200 bytes of file data in the directory.
        self.assertEqual(0x7000 + (729 - 2) * 4096 + 512, 0x9000 + 0x2D5200)
        for size in (0, -2, (3328 - 9) * 4096 + 1):
            with self.assertRaises(ValueError):
                recovery.filesystem_header(size)

    def test_directory_records(self):
        image = recovery.filesystem_header(0x2D5200)
        for off, name, attr, cluster in (
            (0x3000, b"FLIPPYDRIVE", 8, 0), (0x3040, b"BOOTLO~1   ", 16, 2),
            (0x3060, b"FACTORY    ", 32, 0), (0x30A0, b"FORCEU~1   ", 32, 0),
            (0x7000, b".          ", 16, 2), (0x7020, b"..         ", 16, 0),
            (0x7040, b"CONFIGS    ", 16, 3), (0x7080, b"UPDATE~1FPK", 32, 4),
            (0x8000, b".          ", 16, 3), (0x8020, b"..         ", 16, 2),
        ):
            entry = image[off:off + 32]
            self.assertEqual(entry[:11], name)
            self.assertEqual(entry[11], attr)
            self.assertEqual(entry[12], 8 if off in (0x3060, 0x7040) else 0)
            self.assertEqual(struct.unpack_from("<7HI", entry, 14),
                             (0x28F8, 0x5AC6, 0x5AC6, 0, 0x28F8, 0x5AC6, cluster,
                              0x2D5200 if off == 0x7080 else 0))
        for off, checksum, name in ((0x3020, 0x17, "bootloader"), (0x3080, 5, "forceupdate"),
                                    (0x7060, 0x80, "update.fpkg")):
            entry = image[off:off + 32]
            self.assertEqual((entry[0], entry[11], entry[13]), (0x41, 15, checksum))
            title = entry[1:11] + entry[14:26] + entry[28:]
            self.assertEqual(title.decode("utf-16le").split("\0")[0], name)

    def test_manifest_slots(self):
        pkg = bytearray(10 * 1024)
        pkg[:12] = b"FPK1\x01\x04\x06\x00\x0a\0\0\0"
        for i in range(5):
            off = 512 + 1024 * i
            struct.pack_into("<I", pkg, 12 + 4 * i, off)
            struct.pack_into("<I", pkg, 76 + 4 * i, 1024)
            pkg[off:off + 512] = b"FIM1" + bytes([11 + i]) * 508
        header = recovery.manifest(pkg)
        self.assertEqual(len(header), 0xB000)
        self.assertEqual(header[:12], b"FPK1\0\0\0\0\x04\0\0\0")
        self.assertEqual(struct.unpack_from("<4I", header, 12), (512, 1536, 2560, 3584))
        self.assertEqual(struct.unpack_from("<4I", header, 76), (1024,) * 4)
        self.assertFalse(any(header[28:76] + header[92:4096]))
        for i, address in enumerate((0x1000, 0x2000, 0x7000, 0x8000)):
            self.assertEqual(header[address:address + 512], b"FIM1" + bytes([11 + i]) * 508)
            self.assertFalse(any(header[address + 512:address + 4096]))
        self.assertFalse(any(header[0x3000:0x7000] + header[0x9000:]))

    def test_sparse_block_framing(self):
        image = recovery.encode_uf2(((0x10000000, b"B" * 256), (0x10300000, b"F" * 4096)))
        self.assertEqual(len(image), 32 * 512)
        for i in range(32):
            block = image[i * 512:i * 512 + 512]
            address = (0x10000000 if i < 16 else 0x10300000) + (i % 16) * 256
            self.assertEqual(struct.unpack_from("<8I", block),
                             (0x0A324655, 0x9E5D5157, 0x2000, address, 256, i, 32, 0xE48BFF56))
            self.assertEqual(block[-4:], b"0o\xb1\x0a")
            if 0 < i < 16:
                self.assertEqual(block[32:508], b"\xff" * 476)
            else:
                self.assertEqual(block[32:288], (b"B" if i == 0 else b"F") * 256)
                self.assertFalse(any(block[288:508]))
        for addr, size in ((1, 256), (0, 257)):
            with self.assertRaises(ValueError):
                recovery.encode_uf2(((addr, bytes(size)),))

    def test_reject_nonrelease_inputs_before_writing(self):
        with TemporaryDirectory(dir=Path(__file__).resolve().parent) as temp:
            pkg = Path(temp) / 'update.fpkg'
            out = Path(temp) / 'recovery.uf2'
            pkg.write_bytes(b"FPK1")
            out.write_bytes(b"unchanged")
            for target, detail in ((out, "exact 1.4.6"), (pkg, "different files")):
                with patch.object(sys, "argv", ["build_recovery", str(pkg), str(target)]):
                    with redirect_stderr(StringIO()) as err, self.assertRaises(SystemExit):
                        recovery.main()
                    self.assertIn(detail, err.getvalue())
            self.assertEqual(pkg.read_bytes(), b"FPK1")
            self.assertEqual(out.read_bytes(), b"unchanged")


if __name__ == "__main__":
    unittest.main()
